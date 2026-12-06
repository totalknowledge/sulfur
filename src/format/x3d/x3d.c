#define _GNU_SOURCE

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
#include "src/scene/scene_internal.h"

#include <ctype.h>
#include <errno.h>
#include <expat.h>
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
    sulfur_primitive_extrusion_desc desc;
    sulfur_mesh_mappings mappings;
    void *mapping_storage;
    void *fields[4];
};

struct x3d_nurbs_geometry;
static void destroy_nurbs_geometry(struct x3d_nurbs_geometry *geometry);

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
static void destroy_stream_identifiers(struct x3d_stream_identifiers *identifiers);

static void x3d_routes_destroy(sulfur_x3d *model);
static void x3d_interpolator_destroy(struct x3d_interpolator *interpolator);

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
    uint32_t nurbs_axis_root[2], nurbs_divisions[2];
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
    sulfur_audio_channel_config channels;
    uint32_t selected_channel, output_count, input_count, oversample;
    uint32_t *outputs, *feedback_inputs;
    uint32_t feedback_count;
    double max_delay, delay;
    float gain, frequency, detune, quality;
    float dynamics[5];
    sulfur_audio_analyser_config analyser;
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
    bool inline_geometry_bound;
    struct x3d_mesh *meshes;
    sulfur_x3d_scene_info info;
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

struct definition {
    char *name;
    enum element type;
    uint32_t index;
};

struct element_frame {
    enum element type;
    uint32_t definition;
    struct x3d_mesh *mesh;
    bool reused;
};

struct parser {
    sulfur_x3d *document;
    XML_Parser xml;
    locale_t locale;
    sulfur_x3d_diagnostic *diagnostic;
    sulfur_x3d_limits limits;
    sulfur_status status;
    struct element_frame *stack;
    uint32_t depth, elements;
    struct definition *definitions;
    uint32_t definition_count, definition_capacity;
    uint32_t *roots;
    uint32_t root_count, root_capacity;
    bool seen_scene, seen_head;
};

static sulfur_x3d_limits resolve_limits(const sulfur_x3d_limits *limits)
{
    sulfur_x3d_limits result = limits != NULL ? *limits : (sulfur_x3d_limits){0};
    if (result.max_bytes == 0U) result.max_bytes = 16U << 20U;
    if (result.max_elements == 0U) result.max_elements = 4096U;
    if (result.max_depth == 0U) result.max_depth = 128U;
    if (result.max_occurrences == 0U) result.max_occurrences = 16384U;
    return result;
}

static void fail(struct parser *parser, sulfur_status status, const char *reason, const char *field)
{
    if (parser->status != SULFUR_STATUS_SUCCESS) return;
    parser->status = status;
    if (parser->diagnostic != NULL) {
        parser->diagnostic->line = XML_GetCurrentLineNumber64(parser->xml);
        parser->diagnostic->column = XML_GetCurrentColumnNumber64(parser->xml) + 1U;
        snprintf(parser->diagnostic->reason,sizeof(parser->diagnostic->reason),"%s%s%s",
            reason,field != NULL ? " " : "",field != NULL ? field : "");
    }
    XML_StopParser(parser->xml,XML_FALSE);
}

static const char *attribute(const XML_Char **attributes, const char *name)
{
    for (size_t i = 0U; attributes[i] != NULL; i += 2U) {
        if (strcmp(attributes[i],name) == 0) return attributes[i+1U];
    }
    return NULL;
}

static bool token_in(const char *list, const char *name)
{
    const size_t length = strlen(name);
    for (const char *word = list; *word != '\0';) {
        const size_t size = strcspn(word," ");
        if (size == length && memcmp(word,name,length) == 0) return true;
        word += size;
        if (*word == ' ') ++word;
    }
    return false;
}

static bool validate_fields(struct parser *parser, enum element type, const XML_Char **attributes)
{
    const char *const fields[] = {
        [X3D_ROOT] = "profile version xmlns:xsd xsd:noNamespaceSchemaLocation",
        [X3D_HEAD] = "",
        [X3D_META] = "name content",
        [X3D_SCENE] = "",
        [X3D_GROUP] = "bboxCenter bboxSize",
        [X3D_TRANSFORM] = "bboxCenter bboxSize center rotation scale scaleOrientation translation",
        [X3D_SHAPE] = "bboxCenter bboxSize",
        [X3D_APPEARANCE] = "",
        [X3D_MATERIAL] = "ambientIntensity diffuseColor emissiveColor shininess specularColor transparency",
        [X3D_UNLIT] = "emissiveColor transparency",
        [X3D_PHYSICAL] = "baseColor metallic roughness emissiveColor transparency",
        [X3D_BOX] = "size solid",
        [X3D_SPHERE] = "radius solid",
        [X3D_CYLINDER] = "radius height side top bottom solid",
        [X3D_CONE] = "bottomRadius height side bottom solid",
        [X3D_DIRECTIONAL] = "ambientIntensity color direction global intensity on shadows shadowIntensity",
        [X3D_VIEWPOINT] = "description fieldOfView position orientation nearDistance farDistance",
    };
    const bool reused = attribute(attributes,"USE") != NULL;
    for (size_t i = 0U; attributes[i] != NULL; i += 2U) {
        const char *name = attributes[i];
        const bool common = token_in("DEF USE class id containerField",name);
        if (!common && (reused || !token_in(fields[type],name))) {
            fail(parser,SULFUR_STATUS_UNSUPPORTED,"unsupported attribute",name);
            return false;
        }
    }
    const char *container = attribute(attributes,"containerField");
    if (container != NULL) {
        const char *expected = type == X3D_APPEARANCE ? "appearance" :
            type >= X3D_MATERIAL && type <= X3D_PHYSICAL ? "material" :
            type >= X3D_BOX && type <= X3D_CONE ? "geometry" : "children";
        if (strcmp(container,expected) != 0) {
            fail(parser,SULFUR_STATUS_UNSUPPORTED,"unsupported containerField",container);
            return false;
        }
    }
    return true;
}

static bool numbers(struct parser *parser, const XML_Char **attributes, const char *name,
    double *values, size_t count)
{
    const char *cursor = attribute(attributes,name);
    if (cursor == NULL) return true;
    for (size_t i = 0U; i < count; ++i) {
        while (isspace((unsigned char)*cursor) || (i != 0U && *cursor == ',')) ++cursor;
        char *end;
        errno = 0;
        const double value = strtod_l(cursor,&end,parser->locale);
        if (end == cursor || errno == ERANGE || !isfinite(value) ||
            (*end != '\0' && *end != ',' && !isspace((unsigned char)*end)) ||
            memchr(cursor,'x',(size_t)(end-cursor)) != NULL || memchr(cursor,'X',(size_t)(end-cursor)) != NULL) {
            fail(parser,SULFUR_STATUS_INVALID_ARGUMENT,"invalid numeric field",name);
            return false;
        }
        values[i] = value;
        cursor = end;
    }
    while (isspace((unsigned char)*cursor)) ++cursor;
    if (*cursor == '\0') return true;
    fail(parser,SULFUR_STATUS_INVALID_ARGUMENT,"invalid field length",name);
    return false;
}

static bool vector(struct parser *parser, const XML_Char **attributes, const char *name,
    sulfur_vec3d *value)
{
    double xyz[] = {value->x,value->y,value->z};
    if (!numbers(parser,attributes,name,xyz,3U)) return false;
    *value = (sulfur_vec3d){xyz[0],xyz[1],xyz[2]};
    return true;
}

static float scalar(struct parser *parser, const XML_Char **attributes, const char *name,
    float fallback, float min, float max)
{
    double value = fallback;
    if (!numbers(parser,attributes,name,&value,1U)) return fallback;
    if (value < min || value > max) {
        fail(parser,SULFUR_STATUS_INVALID_ARGUMENT,"field outside its range",name);
        return fallback;
    }
    return (float)value;
}

static bool boolean(struct parser *parser, const XML_Char **attributes, const char *name, bool fallback)
{
    const char *value = attribute(attributes,name);
    if (value == NULL) return fallback;
    if (strcmp(value,"true") == 0) return true;
    if (strcmp(value,"false") == 0) return false;
    fail(parser,SULFUR_STATUS_INVALID_ARGUMENT,"invalid boolean field",name);
    return fallback;
}

static sulfur_vec3f color(struct parser *parser, const XML_Char **attributes, const char *name, sulfur_vec3f fallback)
{
    sulfur_vec3d value = {fallback.x,fallback.y,fallback.z};
    if (!vector(parser,attributes,name,&value)) return fallback;
    if (value.x < 0. || value.x > 1. || value.y < 0. || value.y > 1. || value.z < 0. || value.z > 1.) {
        fail(parser,SULFUR_STATUS_INVALID_ARGUMENT,"color outside its range",name);
        return fallback;
    }
    return (sulfur_vec3f){(float)value.x,(float)value.y,(float)value.z};
}

static sulfur_mat4d rotation(struct parser *parser, const XML_Char **attributes, const char *name)
{
    double values[] = {0,0,1,0};
    sulfur_mat4d result = sulfur_mat4d_identity();
    if (numbers(parser,attributes,name,values,4U) &&
        sulfur_transform_rotate_axis_f64((sulfur_vec3d){values[0],values[1],values[2]},values[3],&result) != SULFUR_STATUS_SUCCESS) {
        fail(parser,SULFUR_STATUS_INVALID_ARGUMENT,"invalid rotation axis",name);
    }
    return result;
}

static sulfur_mat4d transform(struct parser *parser, const XML_Char **attributes)
{
    sulfur_vec3d offset = {0}, center = {0}, scale = {1,1,1};
    vector(parser,attributes,"translation",&offset);
    vector(parser,attributes,"center",&center);
    vector(parser,attributes,"scale",&scale);
    const sulfur_mat4d orientation = rotation(parser,attributes,"scaleOrientation");
    const sulfur_mat4d turned = rotation(parser,attributes,"rotation");
    sulfur_mat4d unorient = sulfur_mat4d_transpose(orientation);
    sulfur_mat4d result = sulfur_transform_translation_f64(sulfur_vec3d_add(offset,center));
    result = sulfur_mat4d_mul(result,turned);
    result = sulfur_mat4d_mul(result,orientation);
    result = sulfur_mat4d_mul(result,sulfur_transform_scale_f64(scale));
    result = sulfur_mat4d_mul(result,unorient);
    return sulfur_mat4d_mul(result,sulfur_transform_translation_f64(sulfur_vec3d_scale(center,-1.)));
}

static void *grow(void *data, uint32_t size, uint32_t *capacity, size_t width)
{
    if (size < *capacity) return data;
    const uint64_t count = *capacity == 0U ? 16U : (uint64_t)*capacity*2U;
    if (count > UINT32_MAX || count > SIZE_MAX/width) return NULL;
    void *next = realloc(data,(size_t)count*width);
    if (next != NULL) *capacity = (uint32_t)count;
    return next;
}

static struct definition *find_definition(const struct parser *parser, const char *name)
{
    for (uint32_t i = 0U; i < parser->definition_count; ++i) {
        if (strcmp(parser->definitions[i].name,name) == 0) return &parser->definitions[i];
    }
    return NULL;
}

static sulfur_status link_node(struct parser *parser, const struct element_frame *parent, uint32_t index)
{
    if (parent->type != X3D_SCENE) {
        uint32_t edge;
        return sulfur_scene_add_definition_child(parser->document->scene,parent->definition,index,&edge);
    }
    uint32_t *roots = grow(parser->roots,parser->root_count,&parser->root_capacity,sizeof(*roots));
    if (roots == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    parser->roots = roots;
    parser->roots[parser->root_count++] = index;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status add_node(struct parser *parser, enum element type, const XML_Char **attributes, sulfur_scene_node *node)
{
    if (type == X3D_TRANSFORM) {
        const sulfur_mat4d matrix = transform(parser,attributes);
        const sulfur_vec3d position = {matrix.m[3],matrix.m[7],matrix.m[11]};
        const sulfur_status status = sulfur_transform_relative_f32(matrix,position,&node->local);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        node->placement = (sulfur_scene_placement){.enabled=true,.position=position};
    } else if (type == X3D_DIRECTIONAL) {
        sulfur_scene_light light = sulfur_scene_light_default(SULFUR_LIGHT_DIRECTIONAL);
        light.profile.color_encoding = SULFUR_COLOR_LINEAR;
        light.profile.ambient_mode = SULFUR_LIGHT_AMBIENT_INDEPENDENT;
        light.profile.ambient = scalar(parser,attributes,"ambientIntensity",0.f,0.f,1.f);
        light.intensity = scalar(parser,attributes,"intensity",1.f,0.f,FLT_MAX);
        light.color = color(parser,attributes,"color",light.color);
        sulfur_vec3d direction = {0,0,-1};
        vector(parser,attributes,"direction",&direction);
        light.direction = (sulfur_vec3f){(float)direction.x,(float)direction.y,(float)direction.z};
        light.enabled = boolean(parser,attributes,"on",true);
        light.scope = boolean(parser,attributes,"global",false) ? SULFUR_SCENE_LIGHT_GLOBAL : SULFUR_SCENE_LIGHT_PARENT_SUBTREE;
        light.shadow.requested = boolean(parser,attributes,"shadows",false);
        light.shadow.intensity = scalar(parser,attributes,"shadowIntensity",1.f,0.f,1.f);
        light.shadow.update = SULFUR_SHADOW_WHEN_INVALIDATED;
        return sulfur_scene_add_light(parser->document->scene,&light,&node->light);
    } else if (type == X3D_VIEWPOINT) {
        sulfur_scene_camera camera = {.forward={0,0,-1},.up={0,1,0},.minimum_fov=true};
        camera.vertical_fov = scalar(parser,attributes,"fieldOfView",.25f*SULFUR_MATH_PI_F32,FLT_MIN,
            nextafterf(SULFUR_MATH_PI_F32,0.f));
        camera.near_plane = scalar(parser,attributes,"nearDistance",-1.f,-1.f,FLT_MAX);
        camera.far_plane = scalar(parser,attributes,"farDistance",-1.f,-1.f,FLT_MAX);
        if (camera.near_plane == -1.f) camera.near_plane = .1f;
        if (camera.far_plane == -1.f) camera.far_plane = 1000.f;
        if (!(camera.near_plane > 0.f && camera.far_plane > camera.near_plane)) return SULFUR_STATUS_INVALID_ARGUMENT;
        sulfur_vec3d position = {0,0,10};
        vector(parser,attributes,"position",&position);
        node->placement = (sulfur_scene_placement){.enabled=true,.position=position};
        const sulfur_mat4d orientation = rotation(parser,attributes,"orientation");
        sulfur_status status = sulfur_transform_relative_f32(orientation,(sulfur_vec3d){0},&node->local);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        return sulfur_scene_add_camera(parser->document->scene,&camera,&node->camera);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status make_primitive(enum element type, sulfur_vec3f size, float radius, float height,
    uint32_t segments, uint32_t surfaces, sulfur_primitive_mesh **mesh)
{
    const sulfur_primitive_options uv = {.azimuth_start = SULFUR_MATH_PI_F64 / 2, .mirror_bottom_cap_v = true};
    switch (type) {
    case X3D_BOX: {
        const sulfur_primitive_box_desc desc = {size.x, size.y, size.z, 1, 1, 1, SULFUR_BOX_ALL_FACES};
        return sulfur_primitive_box(&desc, NULL, mesh);
    }
    case X3D_SPHERE:
        return sulfur_primitive_sphere(radius, segments, segments / 2, &uv, mesh);
    case X3D_CYLINDER:
        return sulfur_primitive_cylinder(radius, height, segments, 1, surfaces, &uv, mesh);
    case X3D_CONE:
        return sulfur_primitive_cone(radius, height, segments, 1, surfaces, &uv, mesh);
    default:
        return SULFUR_STATUS_UNSUPPORTED;
    }
}

static sulfur_status geometry(struct parser *parser, struct x3d_mesh *mesh, enum element type, const XML_Char **attributes)
{
    mesh->solid = boolean(parser,attributes,"solid",true);
    if (type == X3D_BOX) {
        sulfur_vec3d size = {2,2,2};
        vector(parser,attributes,"size",&size);
        return make_primitive(type, (sulfur_vec3f){(float)size.x, (float)size.y, (float)size.z},
            0, 0, 32, 0, &mesh->primitive);
    }
    const float radius = scalar(parser,attributes,type == X3D_CONE ? "bottomRadius" : "radius",1.f,FLT_MIN,FLT_MAX);
    if (type == X3D_SPHERE) return make_primitive(type, (sulfur_vec3f){0}, radius, 0, 32, 0, &mesh->primitive);
    const float height = scalar(parser,attributes,"height",2.f,FLT_MIN,FLT_MAX);
    const uint32_t surfaces = (boolean(parser,attributes,"side",true) ? SULFUR_REVOLVED_SIDE : 0U) |
        (boolean(parser,attributes,"bottom",true) ? SULFUR_REVOLVED_BOTTOM : 0U) |
        (type == X3D_CYLINDER && boolean(parser,attributes,"top",true) ? SULFUR_REVOLVED_TOP : 0U);
    if (surfaces == 0U) return SULFUR_STATUS_SUCCESS;
    return make_primitive(type, (sulfur_vec3f){0}, radius, height, 32, surfaces, &mesh->primitive);
}

static void material(struct parser *parser, struct x3d_mesh *mesh, enum element type, const XML_Char **attributes)
{
    const sulfur_shading_model shading = type == X3D_MATERIAL ? SULFUR_SHADING_TRADITIONAL :
        type == X3D_PHYSICAL ? SULFUR_SHADING_PBR : SULFUR_SHADING_UNLIT;
    sulfur_mesh_material result = sulfur_mesh_material_default(shading);
    result.color_encoding = SULFUR_COLOR_LINEAR;
    result.opacity = 1.f - scalar(parser,attributes,"transparency",0.f,0.f,1.f);
    result.coverage = result.opacity < 1.f ? SULFUR_COVERAGE_BLENDED : SULFUR_COVERAGE_OPAQUE;
    result.emissive = color(parser,attributes,"emissiveColor",type == X3D_UNLIT ? (sulfur_vec3f){1,1,1} : (sulfur_vec3f){0});
    if (type == X3D_UNLIT) {
        result.diffuse = result.emissive;
        result.emissive = (sulfur_vec3f){0};
    } else {
        result.diffuse = color(parser,attributes,type == X3D_PHYSICAL ? "baseColor" : "diffuseColor",
            type == X3D_PHYSICAL ? (sulfur_vec3f){1,1,1} : (sulfur_vec3f){.8f,.8f,.8f});
        if (type == X3D_MATERIAL) {
            result.ambient_uses_diffuse = true;
            result.ambient_intensity = scalar(parser,attributes,"ambientIntensity",.2f,0.f,1.f);
            result.ambient_intensity_explicit = true;
            result.normalized_shininess = scalar(parser,attributes,"shininess",.2f,0.f,1.f);
            result.normalized_shininess_explicit = true;
            result.specular = color(parser,attributes,"specularColor",(sulfur_vec3f){0});
        } else {
            result.pbr.metallic = scalar(parser,attributes,"metallic",1.f,0.f,1.f);
            result.pbr.roughness = scalar(parser,attributes,"roughness",1.f,0.f,1.f);
        }
    }
    mesh->material = result;
}

static bool child_allowed(enum element parent, enum element child)
{
    if (parent == X3D_ROOT) return child == X3D_HEAD || child == X3D_SCENE;
    if (parent == X3D_HEAD) return child == X3D_META;
    if (parent == X3D_SCENE || parent == X3D_GROUP || parent == X3D_TRANSFORM) {
        return (child >= X3D_GROUP && child <= X3D_SHAPE) || child == X3D_DIRECTIONAL || child == X3D_VIEWPOINT;
    }
    if (parent == X3D_SHAPE) return child == X3D_APPEARANCE || (child >= X3D_BOX && child <= X3D_CONE);
    return parent == X3D_APPEARANCE && child >= X3D_MATERIAL && child <= X3D_PHYSICAL;
}

static void XMLCALL start(void *user, const XML_Char *name, const XML_Char **attributes)
{
    struct parser *parser = user;
    if (parser->status != SULFUR_STATUS_SUCCESS) return;
    if (parser->elements == parser->limits.max_elements || parser->depth == parser->limits.max_depth) {
        fail(parser,SULFUR_STATUS_INVALID_RANGE,"X3D document limit exceeded",name);
        return;
    }
    ++parser->elements;
    const char *const names[] = {"X3D","head","meta","Scene","Group","Transform","Shape","Appearance","Material",
        "UnlitMaterial","PhysicalMaterial","Box","Sphere","Cylinder","Cone","DirectionalLight","Viewpoint"};
    enum element type = X3D_ROOT;
    while (type < X3D_UNKNOWN && strcmp(name,names[type]) != 0) ++type;
    if (type == X3D_UNKNOWN) {
        fail(parser,SULFUR_STATUS_UNSUPPORTED,"unsupported element",name);
        return;
    }
    struct element_frame *parent = parser->depth == 0U ? NULL : &parser->stack[parser->depth-1U];
    if (parent == NULL ? type != X3D_ROOT : parent->reused || !child_allowed(parent->type,type)) {
        fail(parser,SULFUR_STATUS_INVALID_ARGUMENT,"unexpected element",name);
        return;
    }
    if (!validate_fields(parser,type,attributes)) return;
    struct element_frame *frame = &parser->stack[parser->depth++];
    *frame = (struct element_frame){.type=type,.definition=UINT32_MAX,.mesh=parent != NULL ? parent->mesh : NULL};
    if (type == X3D_SCENE || type == X3D_HEAD) {
        bool *seen = type == X3D_SCENE ? &parser->seen_scene : &parser->seen_head;
        if (*seen || (type == X3D_HEAD && parser->seen_scene)) {
            fail(parser,SULFUR_STATUS_INVALID_ARGUMENT,"unexpected repeated or misplaced",name);
            return;
        }
        *seen = true;
    }
    const char *def = attribute(attributes,"DEF"), *use = attribute(attributes,"USE");
    const bool node = type == X3D_GROUP || type == X3D_TRANSFORM || type == X3D_SHAPE ||
        type == X3D_DIRECTIONAL || type == X3D_VIEWPOINT;
    if (!node && (def != NULL || use != NULL)) {
        fail(parser,SULFUR_STATUS_UNSUPPORTED,"DEF/USE is unavailable for",name);
        return;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (use != NULL) {
        const struct definition *definition = find_definition(parser,use);
        if (def != NULL || definition == NULL || definition->type != type) {
            fail(parser,SULFUR_STATUS_INVALID_ARGUMENT,"invalid USE",use);
            return;
        }
        frame->reused = true;
        status = link_node(parser,parent,definition->index);
    } else if (node) {
        if (def != NULL && (*def == '\0' || find_definition(parser,def) != NULL)) {
            fail(parser,SULFUR_STATUS_INVALID_ARGUMENT,"invalid or repeated DEF",def);
            return;
        }
        sulfur_scene_node descriptor = sulfur_scene_node_default();
        const char *description = type == X3D_VIEWPOINT ? attribute(attributes,"description") : NULL;
        descriptor.name = def != NULL ? def : description != NULL ? description : name;
        status = add_node(parser,type,attributes,&descriptor);
        if (status == SULFUR_STATUS_SUCCESS && parser->status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_add_definition(parser->document->scene,&descriptor,&frame->definition);
        }
        if (status == SULFUR_STATUS_SUCCESS && parser->status == SULFUR_STATUS_SUCCESS) {
            status = link_node(parser,parent,frame->definition);
        }
        if (status == SULFUR_STATUS_SUCCESS && def != NULL && parser->status == SULFUR_STATUS_SUCCESS) {
            struct definition *definitions = grow(parser->definitions,parser->definition_count,
                &parser->definition_capacity,sizeof(*definitions));
            if (definitions == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
            else {
                parser->definitions = definitions;
                char *copy = strdup(def);
                if (copy == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
                else parser->definitions[parser->definition_count++] = (struct definition){copy,type,frame->definition};
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && type == X3D_SHAPE) {
            frame->mesh = calloc(1U,sizeof(*frame->mesh));
            if (frame->mesh == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
            else {
                frame->mesh->next = parser->document->meshes;
                frame->mesh->material = sulfur_mesh_material_default(SULFUR_SHADING_UNLIT);
                parser->document->meshes = frame->mesh;
            }
        }
    } else if (type == X3D_APPEARANCE || (type >= X3D_MATERIAL && type <= X3D_CONE)) {
        struct x3d_mesh *mesh = frame->mesh;
        if (type == X3D_APPEARANCE) {
            if (mesh->appearance_seen) status = SULFUR_STATUS_INVALID_ARGUMENT;
            mesh->appearance_seen = true;
        } else if (type <= X3D_PHYSICAL) {
            if (mesh->material_seen) status = SULFUR_STATUS_INVALID_ARGUMENT;
            else material(parser,mesh,type,attributes);
            mesh->material_seen = true;
        } else {
            if (mesh->geometry_seen) status = SULFUR_STATUS_INVALID_ARGUMENT;
            else status = geometry(parser,mesh,type,attributes);
            mesh->geometry_seen = true;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) fail(parser,status,"cannot create",name);
}

static sulfur_status describe_primitive(struct x3d_mesh *mesh, sulfur_scene_mesh *descriptor)
{
    sulfur_status status = sulfur_mesh_asset_from_primitive(mesh->primitive, mesh->sections,
        sizeof(mesh->sections) / sizeof(mesh->sections[0]), &descriptor->geometry);
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t i = 0; i < descriptor->geometry.section_count; ++i) {
            mesh->sections[i].material = 0;
        }
        mesh->material.double_sided = !mesh->solid;
        mesh->material.double_sided_explicit = true;
        descriptor->geometry.materials = &mesh->material;
        descriptor->geometry.material_count = 1;
    }
    return status;
}

static void XMLCALL end(void *user, const XML_Char *name)
{
    struct parser *parser = user;
    if (parser->status != SULFUR_STATUS_SUCCESS || parser->depth == 0U) return;
    const struct element_frame frame = parser->stack[--parser->depth];
    struct x3d_mesh *mesh = frame.mesh;
    if (frame.type != X3D_SHAPE || frame.reused || mesh->primitive == NULL) return;
    sulfur_scene_mesh descriptor = {0};
    sulfur_status status = describe_primitive(mesh, &descriptor);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_scene *scene = parser->document->scene;
        sulfur_scene_node node = *sulfur_scene_get_definition(scene,frame.definition);
        status = sulfur_scene_add_mesh(scene,&descriptor,&node.mesh);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_set_definition(scene,frame.definition,&node);
    }
    if (status != SULFUR_STATUS_SUCCESS) fail(parser,status,"cannot construct",name);
}

static void XMLCALL character_data(void *user, const XML_Char *text, int size)
{
    struct parser *parser = user;
    for (int i = 0; i < size; ++i) {
        if (!isspace((unsigned char)text[i])) {
            fail(parser,SULFUR_STATUS_INVALID_ARGUMENT,"unexpected character data",NULL);
            return;
        }
    }
}

static void XMLCALL doctype(void *user, const XML_Char *name, const XML_Char *system,
    const XML_Char *public_id, int internal_subset)
{
    (void)system;
    (void)public_id;
    if (internal_subset || strcmp(name,"X3D") != 0) {
        fail(user,SULFUR_STATUS_UNSUPPORTED,"unsupported document type declaration",name);
    }
}

static void destroy_extrusion(struct x3d_extrusion *extrusion)
{
    if (extrusion == NULL) return;
    for (unsigned i = 0; i < 4; ++i) free(extrusion->fields[i]);
    free(extrusion->mapping_storage);
    free(extrusion);
}

void sulfur_x3d_destroy(sulfur_x3d *document)
{
    if (document == NULL || atomic_fetch_sub_explicit(&document->references, 1, memory_order_acq_rel) != 1) return;
    free((void *)document->info.diagnostics);
    for (uint32_t i = 0; i < document->audio_clip_count; ++i) {
        sulfur_audio_resource_destroy(document->audio_clips[i].resource);
        free(document->audio_clips[i].encoded);
        free(document->audio_clips[i].device);
        destroy_stream_identifiers(&document->audio_clips[i].identifiers);
        sulfur_audio_periodic_wave_destroy(document->audio_clips[i].wave);
    }
    free(document->audio_clips);
    for (uint32_t i = 0; i < document->sound_count; ++i) {
        free(document->sounds[i].device);
        destroy_stream_identifiers(&document->sounds[i].identifiers);
        free(document->sounds[i].processor.outputs);
        free(document->sounds[i].processor.feedback_inputs);
        free(document->sounds[i].processor.samples);
    }
    free(document->sounds);
    sulfur_scene_destroy(document->scene);
    sulfur_scene_document_destroy(document->external_model);
    while (document->next_document != NULL) {
        sulfur_x3d *imported = document->next_document;
        document->next_document = imported->next_document;
        imported->next_document = NULL;
        sulfur_x3d_destroy(imported);
    }
    sulfur_x3d_document_destroy(document->expanded_document);
    sulfur_x3d_document_destroy(document->imported_document);
    while (document->meshes != NULL) {
        struct x3d_mesh *mesh = document->meshes;
        document->meshes = mesh->next;
        sulfur_primitive_mesh_destroy(mesh->primitive);
        destroy_extrusion(mesh->extrusion);
        destroy_nurbs_geometry(mesh->nurbs);
        if (mesh->is_text) sulfur_spatial_text_destroy(&mesh->text);
        else sulfur_mesh_destroy(mesh->explicit_mesh);
        free(mesh->local_materials);
        free(mesh->shared_materials);
        free(mesh);
    }
    for (uint32_t i = 0; i < document->description_count; ++i) {
        free(document->viewpoints[i].description);
    }
    free(document->viewpoints);
    free(document->viewpoint_occurrences);
    for (uint32_t i = 0; i < document->binding_count; ++i) {
        struct x3d_binding *binding = &document->bindings[i];
        if (binding->background != NULL) {
            free(binding->background->stops);
            free(binding->background);
        }
        for (uint32_t t = 0; t < binding->texture_count; ++t) {
            free((void *)binding->textures[t].mapping);
        }
        free(binding->textures);
        free(binding->language);
        struct x3d_deformation *deform = binding->deformation;
        if (deform != NULL) {
            for (uint32_t j = 0; j < deform->morph_count; ++j) {
                free((void *)deform->shapes[j].positions);
                free((void *)deform->morphs[j].name);
            }
            free(deform->morphs);
            free(deform->shapes);
            free(deform->sources);
            free(deform->positions);
            free(deform->normals);
            free(deform->joints);
            free(deform->first_influence);
            free(deform->influences);
            free(deform);
        }
        x3d_interpolator_destroy(binding->interpolator);
    }
    free(document->bindings);
    x3d_routes_destroy(document);
    for (uint32_t i = document->authored_interpolator_count;
         document->interpolators != NULL && i < document->interpolator_count; ++i) {
        free(document->interpolators[i]);
    }
    free(document->interpolators);
    for (uint32_t i = 0; i < document->image_count; ++i) {
        free((void *)document->images[i].path);
        sulfur_image_destroy((sulfur_image *)document->images[i].image);
    }
    free(document->images);
    sulfur_font_cache_destroy(document->font_cache);
    free((void *)document->info.title);
    free(document->source);
    free(document);
}

const sulfur_scene_asset *sulfur_x3d_get_scene(const sulfur_x3d *document)
{
    return document != NULL ? document->asset : NULL;
}

sulfur_status sulfur_x3d_load_memory(const void *data, size_t size, const sulfur_x3d_limits *limits,
    sulfur_x3d_diagnostic *diagnostic, sulfur_x3d **out)
{
    if (out == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *out = NULL;
    if (diagnostic != NULL) *diagnostic = (sulfur_x3d_diagnostic){0};
    if (data == NULL || size == 0U) return SULFUR_STATUS_INVALID_ARGUMENT;
    struct parser parser = {.limits=resolve_limits(limits),.diagnostic=diagnostic};
    if (size > parser.limits.max_bytes || size > INT_MAX || parser.limits.max_depth > 1024U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_x3d *document = calloc(1U,sizeof(*document));
    if (document == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    atomic_init(&document->references, 1);
    parser.document = document;
    sulfur_status status = sulfur_scene_create(NULL,&document->scene);
    const sulfur_scene_limits scene_limits = {.max_depth=parser.limits.max_depth,.max_occurrences=parser.limits.max_occurrences};
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_set_limits(document->scene,&scene_limits);
    if (status == SULFUR_STATUS_SUCCESS) {
        parser.xml = XML_ParserCreate(NULL);
        parser.locale = newlocale(LC_NUMERIC_MASK,"C",(locale_t)0);
        parser.stack = calloc(parser.limits.max_depth,sizeof(*parser.stack));
        if (parser.xml == NULL || parser.locale == (locale_t)0 || parser.stack == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        XML_SetUserData(parser.xml,&parser);
        XML_SetElementHandler(parser.xml,start,end);
        XML_SetCharacterDataHandler(parser.xml,character_data);
        XML_SetStartDoctypeDeclHandler(parser.xml,doctype);
        XML_SetParamEntityParsing(parser.xml,XML_PARAM_ENTITY_PARSING_NEVER);
        if (XML_Parse(parser.xml,data,(int)size,XML_TRUE) != XML_STATUS_OK && parser.status == SULFUR_STATUS_SUCCESS) {
            fail(&parser,SULFUR_STATUS_INVALID_ARGUMENT,XML_ErrorString(XML_GetErrorCode(parser.xml)),NULL);
        }
        if (parser.status == SULFUR_STATUS_SUCCESS && !parser.seen_scene) {
            fail(&parser,SULFUR_STATUS_INVALID_ARGUMENT,"missing Scene element",NULL);
        }
        status = parser.status;
    }
    for (uint32_t i = 0U; i < parser.root_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        uint32_t occurrence;
        status = sulfur_scene_instantiate(document->scene,parser.roots[i],UINT32_MAX,&occurrence);
    }
    if (status != SULFUR_STATUS_SUCCESS && parser.status == SULFUR_STATUS_SUCCESS && diagnostic != NULL &&
        diagnostic->reason[0] == '\0') {
        snprintf(diagnostic->reason,sizeof(diagnostic->reason),"cannot finalize X3D scene (%s)",sulfur_status_string(status));
    }
    for (uint32_t i = 0U; i < parser.definition_count; ++i) free(parser.definitions[i].name);
    free(parser.definitions);
    free(parser.roots);
    free(parser.stack);
    if (parser.locale != (locale_t)0) freelocale(parser.locale);
    if (parser.xml != NULL) XML_ParserFree(parser.xml);
    if (status == SULFUR_STATUS_SUCCESS) {
        document->asset = sulfur_scene_get_asset(document->scene);
        *out = document;
    } else {
        sulfur_x3d_destroy(document);
    }
    return status;
}

sulfur_status sulfur_x3d_load_file(const char *path, const sulfur_x3d_limits *limits,
    sulfur_x3d_diagnostic *diagnostic, sulfur_x3d **out)
{
    if (out == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *out = NULL;
    if (diagnostic != NULL) *diagnostic = (sulfur_x3d_diagnostic){0};
    if (path == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_x3d_limits resolved = resolve_limits(limits);
    sulfur_asset_resource resource;
    sulfur_status status = sulfur_asset_load(path, resolved.max_bytes, &resource);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_x3d_load_memory(resource.data, resource.size, &resolved, diagnostic, out);
    } else {
        if (diagnostic != NULL) {
            snprintf(diagnostic->reason, sizeof(diagnostic->reason), "cannot read X3D document");
        }
        if (status == SULFUR_STATUS_TRANSFER_FAILED) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    sulfur_asset_resource_release(&resource);
    return status;
}

enum { X3D_IMAGE_COUNT = 256 };

struct composition {
    const sulfur_x3d_config *config;
    sulfur_x3d *root, *last;
    sulfur_mesh_image *images;
    sulfur_font_cache *font_cache;
    uint32_t image_count, documents, nodes, definitions, interpolator_count, inherited_depth;
    size_t parsed_bytes, image_bytes, geometry_bytes, interpolator_bytes, script_bytes;
    sulfur_asset_transfer_scope transfer;
    asset_deadline deadline;
};

static sulfur_status composition_status(const struct composition *composition)
{
    switch (asset_deadline_check(&composition->deadline)) {
    case SULFUR_ASSET_CANCELLED: return SULFUR_STATUS_RESOURCE_BUSY;
    case SULFUR_ASSET_TIMEOUT: return SULFUR_STATUS_INVALID_RANGE;
    default: return SULFUR_STATUS_SUCCESS;
    }
}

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

static void conversion_diagnostic(sulfur_x3d_document_diagnostic *diagnostic, sulfur_x3d_diagnostic_kind kind,
    const sulfur_x3d_node *node, const char *field, const char *reason)
{
    if (diagnostic == NULL) {
        return;
    }
    *diagnostic = (sulfur_x3d_document_diagnostic){.kind = kind, .occurrences = kind != SULFUR_X3D_DIAGNOSTIC_NONE};
    if (node != NULL) {
        diagnostic->line = node->line;
        diagnostic->column = node->column;
        snprintf(diagnostic->node, sizeof(diagnostic->node), "%s", node->type);
        if (node->def != NULL) snprintf(diagnostic->def, sizeof(diagnostic->def), "%s", node->def);
    }
    if (field != NULL) {
        snprintf(diagnostic->field, sizeof(diagnostic->field), "%s", field);
    }
    snprintf(diagnostic->reason, sizeof(diagnostic->reason), "%s", reason);
}

static void diagnostic_source_at(sulfur_x3d_document_diagnostic *diagnostic, const sulfur_x3d_document *document,
    const sulfur_x3d_node *node)
{
    const char *source = node != NULL ? x3d_document_node_source(document, node->id) : sulfur_x3d_get_info(document)->source;
    if (diagnostic != NULL && source != NULL) {
        if (diagnostic->source[0] == '\0') snprintf(diagnostic->source, sizeof(diagnostic->source), "%s", source);
        if (diagnostic->effective_url[0] == '\0' && (strncmp(source, "https://", 8) == 0 || strncmp(source, "http://", 7) == 0))
            snprintf(diagnostic->effective_url, sizeof(diagnostic->effective_url), "%s", source);
    }
}

static void diagnostic_source(sulfur_x3d_document_diagnostic *diagnostic, const sulfur_x3d_document *document)
{
    if (diagnostic != NULL && diagnostic->source[0] == '\0') diagnostic_source_at(diagnostic, document, NULL);
}

static void resource_diagnostic_url(sulfur_x3d_document_diagnostic *diagnostic, const sulfur_asset_location *location,
    const char *reference);

static bool accumulate_diagnostic(sulfur_x3d_document_diagnostic *list, size_t count,
    const sulfur_x3d_document_diagnostic *diagnostic)
{
    for (size_t i = 0; i < count; ++i) {
        sulfur_x3d_document_diagnostic *entry = &list[i];
        if (entry->kind == diagnostic->kind && entry->recovered == diagnostic->recovered &&
            entry->line == diagnostic->line && entry->column == diagnostic->column &&
            strcmp(entry->source, diagnostic->source) == 0 && strcmp(entry->effective_url, diagnostic->effective_url) == 0 &&
            strcmp(entry->node, diagnostic->node) == 0 && strcmp(entry->def, diagnostic->def) == 0 &&
            strcmp(entry->field, diagnostic->field) == 0 && strcmp(entry->reason, diagnostic->reason) == 0 &&
            strcmp(entry->callback,diagnostic->callback) == 0 && strcmp(entry->stack,diagnostic->stack) == 0) {
            entry->occurrences = diagnostic->occurrences > SIZE_MAX-entry->occurrences ?
                SIZE_MAX : entry->occurrences+diagnostic->occurrences;
            if (diagnostic->has_timestamp) entry->timestamp = diagnostic->timestamp;
            return true;
        }
    }
    return false;
}

static void retain_diagnostic(sulfur_x3d *model, const sulfur_x3d_document_diagnostic *diagnostic)
{
    enum { MAX_DIAGNOSTICS = 512 };
    sulfur_x3d_scene_info *info = &model->info;
    sulfur_x3d_document_diagnostic *list = (sulfur_x3d_document_diagnostic *)info->diagnostics;
    if (accumulate_diagnostic(list,info->diagnostic_count,diagnostic)) return;
    if (info->diagnostic_count < MAX_DIAGNOSTICS && info->diagnostic_count == model->diagnostic_capacity) {
        const size_t capacity = model->diagnostic_capacity == 0 ? 8 : model->diagnostic_capacity * 2;
        sulfur_x3d_document_diagnostic *entries = realloc(list, capacity * sizeof(*entries));
        if (entries != NULL) {
            info->diagnostics = list = entries;
            model->diagnostic_capacity = capacity;
        } else model->diagnostic_allocation_failed = true;
    }
    if (info->diagnostic_count < model->diagnostic_capacity) list[info->diagnostic_count++] = *diagnostic;
    else info->dropped_diagnostic_count += diagnostic->occurrences;
}

static void record_diagnostic(sulfur_x3d *model, const sulfur_x3d_document_diagnostic *diagnostic)
{
    if (!diagnostic->recovered) {
        switch (diagnostic->kind) {
        case SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED:
        case SULFUR_X3D_DIAGNOSTIC_VERSION:
        case SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_NODE:
        case SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_FIELD:
        case SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_VALUE:
        case SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_RENDERING:
        case SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_RUNTIME:
        case SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_NAVIGATION:
        case SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_COLLISION:
        case SULFUR_X3D_DIAGNOSTIC_SCRIPT_LANGUAGE:
        case SULFUR_X3D_DIAGNOSTIC_SCRIPT_BINDING:
            if (model->info.unsupported_count == 0) {
                model->info.first_unsupported = *diagnostic;
            }
            model->info.unsupported_count += diagnostic->occurrences;
            break;
        default:
            break;
        }
    }
    retain_diagnostic(model, diagnostic);
}

static sulfur_status composition_resource(struct conversion *conversion, const sulfur_x3d_node *node,
    size_t index, size_t limit, sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    *resource = (sulfur_asset_resource){0};
    *location = (sulfur_asset_location){0};
    struct composition *composition = conversion->composition;
    sulfur_status status = composition_status(composition);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_asset_transfer_scope_begin(&composition->transfer,limit,&limit);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = sulfur_x3d_resolve_resource_at(conversion->document,node->id,index,limit,resource,location);
    if (status == SULFUR_STATUS_SUCCESS) {
        (void)sulfur_asset_transfer_scope_charge(&composition->transfer,resource->size);
        status = composition_status(composition);
    }
    return status;
}

static void conversion_warning(struct conversion *conversion, const sulfur_x3d_node *node,
    const char *field, const char *reason, sulfur_x3d_diagnostic_kind kind, bool recovered)
{
    const char *prototype = node != NULL ? x3d_document_proto_failure(conversion->document,node->id) : NULL;
    if (prototype != NULL) {
        kind = SULFUR_X3D_DIAGNOSTIC_PROTOTYPE;
        field = "name";
        reason = prototype;
    }
    sulfur_x3d_document_diagnostic diagnostic;
    conversion_diagnostic(&diagnostic, kind, node, field, reason);
    diagnostic_source_at(&diagnostic, conversion->document, node);
    sulfur_x3d_scene_info *info = &conversion->model->info;
    diagnostic.recovered = recovered;
    size_t count = 0, omitted = 0;
    const sulfur_x3d_document_diagnostic *attempts = prototype != NULL ?
        x3d_document_proto_diagnostics(conversion->document,node->id,&count,&omitted) : NULL;
    record_diagnostic(conversion->model, &diagnostic);
    for (size_t i = 0; i < count; ++i) {
        sulfur_x3d_document_diagnostic entry = attempts[i];
        if (entry.line == 0) {
            entry.line = diagnostic.line;
            entry.column = diagnostic.column;
        }
        if (entry.node[0] == '\0') snprintf(entry.node,sizeof(entry.node),"%s",diagnostic.node);
        if (entry.def[0] == '\0') snprintf(entry.def,sizeof(entry.def),"%s",diagnostic.def);
        diagnostic_source_at(&entry,conversion->document,node);
        record_diagnostic(conversion->model,&entry);
    }
    info->dropped_diagnostic_count += omitted;
}

static bool deferred_node(const sulfur_x3d_node *node)
{
    return node != NULL && token_in("Script ComposedShader PackagedShader ProgramShader ShaderPart ShaderProgram", node->type);
}

static bool metadata_node(const sulfur_x3d_node *node)
{
    return token_in("MetadataBoolean MetadataDouble MetadataFloat MetadataInteger MetadataSet MetadataString", node->type) &&
        (node->container_field == NULL || strcmp(node->container_field, "metadata") == 0);
}

static void unsupported(struct conversion *conversion, const sulfur_x3d_node *node,
    const char *field, const char *reason)
{
    if (node != NULL && field == NULL && metadata_node(node)) return;
    if (node != NULL && field == NULL && strcmp(node->type,"Script") == 0) {
        if (conversion->composition->config->enable_scripts) return;
        const sulfur_x3d_field *url = sulfur_x3d_find_field(conversion->document,node->id,"url");
        if ((url != NULL && url->count != 0) || (node->text != NULL && *node->text != '\0')) {
            conversion_warning(conversion,node,NULL,"Document Script execution is disabled",
                SULFUR_X3D_DIAGNOSTIC_SCRIPT_PERMISSION, false);
            return;
        }
    }
    const bool executable = deferred_node(node);
    conversion_warning(conversion, node, field, executable ? "Document-supplied execution is deferred" : reason,
        executable ? (strcmp(node->type, "Script") == 0 ? SULFUR_X3D_DIAGNOSTIC_DEFERRED_EXECUTION :
            SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_RENDERING) :
        field == NULL ? SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_NODE : SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_FIELD, false);
}

static sulfur_status invalid_field(struct conversion *conversion, const sulfur_x3d_node *node,
    const char *field, const char *reason)
{
    conversion_diagnostic(conversion->diagnostic, SULFUR_X3D_DIAGNOSTIC_FIELD, node, field, reason);
    diagnostic_source_at(conversion->diagnostic, conversion->document, node);
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

static const sulfur_x3d_node *resolved_node(struct conversion *conversion, const sulfur_x3d_node *node,
    const char *container, bool allow_use)
{
    if (node->container_field != NULL && strcmp(node->container_field, container) != 0) {
        unsupported(conversion, node, "containerField", "Unsupported node placement");
        return NULL;
    }
    if (node->use == NULL) {
        return node;
    }
    if (!allow_use) {
        unsupported(conversion, node, "USE", "USE is unavailable for this node type");
        return NULL;
    }
    if (node->use_target != SULFUR_X3D_NO_NODE && node->use_target > node->id &&
        token_in("Coordinate CoordinateDouble",node->type)) {
        conversion_warning(conversion,node,"USE","Resolved a forward coordinate reference",SULFUR_X3D_DIAGNOSTIC_REFERENCE, true);
    }
    return sulfur_x3d_get_node(conversion->document, node->use_target);
}

static void inspect_fields(struct conversion *conversion, const sulfur_x3d_node *node, const char *supported)
{
    for (size_t i = 0; i < node->field_count; ++i) {
        const sulfur_x3d_field *field = sulfur_x3d_get_field(conversion->document, node->first_field + i);
        if (!token_in("DEF USE class id style containerField", field->name) && !token_in(supported, field->name)) {
            unsupported(conversion, node, field->name, "Unsupported field in static scene conversion");
        }
    }
}

static void inspect_children(struct conversion *conversion, const sulfur_x3d_node *node)
{
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(conversion->document, node->first_child);
         child != NULL; child = sulfur_x3d_get_node(conversion->document, child->next_sibling)) {
        if (!metadata_node(child)) unsupported(conversion, child, NULL, "Unsupported child in static scene conversion");
    }
}

static float document_number(const struct conversion *conversion, const sulfur_x3d_node *node,
    const char *name, float fallback)
{
    const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document, node->id, name);
    return field == NULL ? fallback : (float)field->value.numbers[0];
}

static bool document_boolean(const struct conversion *conversion, const sulfur_x3d_node *node, const char *name)
{
    const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document, node->id, name);
    return field == NULL || field->value.boolean;
}

static sulfur_vec3f document_vector(const struct conversion *conversion, const sulfur_x3d_node *node,
    const char *name, sulfur_vec3f fallback)
{
    const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document, node->id, name);
    return field == NULL ? fallback : (sulfur_vec3f){(float)field->value.numbers[0],
        (float)field->value.numbers[1], (float)field->value.numbers[2]};
}

static bool x3d_version_four(const struct conversion *conversion)
{
    return sulfur_x3d_get_info(conversion->document)->version[0] == '4';
}

static enum element material_type(const sulfur_x3d_node *node)
{
    if (node == NULL) return X3D_UNKNOWN;
    if (strcmp(node->type, "Material") == 0) return X3D_MATERIAL;
    if (strcmp(node->type, "PhysicalMaterial") == 0) return X3D_PHYSICAL;
    if (strcmp(node->type, "UnlitMaterial") == 0) return X3D_UNLIT;
    if (strcmp(node->type, "TwoSidedMaterial") == 0) return X3D_TWO_SIDED;
    return X3D_UNKNOWN;
}

static sulfur_status traditional_material(const struct conversion *conversion, const sulfur_x3d_node *node,
    bool back, sulfur_mesh_material *material)
{
    static const char *const fields[2][6] = {
        {"ambientIntensity", "diffuseColor", "emissiveColor", "specularColor", "shininess", "transparency"},
        {"backAmbientIntensity", "backDiffuseColor", "backEmissiveColor", "backSpecularColor", "backShininess", "backTransparency"},
    };
    const char *const *names = fields[back];
    const float ambient = document_number(conversion, node, names[0], .2f);
    const float shininess = document_number(conversion, node, names[4], .2f);
    const float transparency = document_number(conversion, node, names[5], 0);
    if (ambient < 0 || ambient > 1 || shininess < 0 || shininess > 1 || transparency < 0 || transparency > 1) {
        conversion_diagnostic(conversion->diagnostic, SULFUR_X3D_DIAGNOSTIC_FIELD, node,
            ambient < 0 || ambient > 1 ? names[0] : shininess < 0 || shininess > 1 ? names[4] : names[5],
            "Expected a value between zero and one");
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    material->diffuse = document_vector(conversion, node, names[1], (sulfur_vec3f){.8f, .8f, .8f});
    material->emissive = document_vector(conversion, node, names[2], (sulfur_vec3f){0});
    material->specular = document_vector(conversion, node, names[3], (sulfur_vec3f){0});
    material->ambient = sulfur_vec3f_scale(material->diffuse, ambient);
    material->ambient_intensity = ambient;
    material->ambient_intensity_explicit = true;
    material->ambient_uses_diffuse = true;
    material->normalized_shininess = shininess;
    material->normalized_shininess_explicit = true;
    material->opacity = 1 - transparency;
    return SULFUR_STATUS_SUCCESS;
}

static const struct x3d_texture_field {
    const char *field, *mapping;
    unsigned material_types;
} material_texture_fields[] = {
    {"emissiveTexture", "emissiveTextureMapping", (1U << X3D_MATERIAL) | (1U << X3D_PHYSICAL) | (1U << X3D_UNLIT)},
    {"normalTexture", "normalTextureMapping", (1U << X3D_MATERIAL) | (1U << X3D_PHYSICAL) | (1U << X3D_UNLIT)},
    {"occlusionTexture", "occlusionTextureMapping", (1U << X3D_MATERIAL) | (1U << X3D_PHYSICAL)},
    {"baseTexture", "baseTextureMapping", 1U << X3D_PHYSICAL},
    {"metallicRoughnessTexture", "metallicRoughnessTextureMapping", 1U << X3D_PHYSICAL},
    {"ambientTexture", "ambientTextureMapping", 1U << X3D_MATERIAL},
    {"diffuseTexture", "diffuseTextureMapping", 1U << X3D_MATERIAL},
    {"shininessTexture", "shininessTextureMapping", 1U << X3D_MATERIAL},
    {"specularTexture", "specularTextureMapping", 1U << X3D_MATERIAL},
};

static sulfur_status material_textures(struct conversion *conversion, const sulfur_x3d_node *node, enum element type)
{
    const sulfur_x3d_document *document = conversion->document;
    enum { TEXTURE_FIELDS = sizeof(material_texture_fields) / sizeof(*material_texture_fields) };
    const sulfur_x3d_node *sources[TEXTURE_FIELDS] = {0};
    struct x3d_binding *binding = &conversion->model->bindings[node->id];
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document, node->first_child);
         child != NULL; child = sulfur_x3d_get_node(document, child->next_sibling)) {
        unsigned i = 0;
        for (; i < TEXTURE_FIELDS; ++i) {
            const struct x3d_texture_field *field = &material_texture_fields[i];
            if ((field->material_types & (1U << type)) != 0 && child->container_field != NULL &&
                strcmp(child->container_field, field->field) == 0) break;
        }
        if (i == TEXTURE_FIELDS) {
            unsupported(conversion, child, NULL, "Unsupported material child");
            continue;
        }
        if (!x3d_version_four(conversion)) {
            return invalid_field(conversion, child, "containerField", "Material texture fields require X3D 4.0");
        }
        if (!token_in("ImageTexture PixelTexture MovieTexture ImageTexture3D PixelTexture3D "
            "ComposedTexture3D ComposedCubeMapTexture GeneratedCubeMapTexture ImageCubeMapTexture",
            child->type)) {
            return invalid_field(conversion, child, "containerField", "Expected a single texture node");
        }
        if (sources[i] != NULL) {
            return invalid_field(conversion, child, "containerField", "Material texture field has more than one child");
        }
        sources[i] = resolved_node(conversion, child, material_texture_fields[i].field, true);
    }
    sulfur_x3d_material_texture textures[TEXTURE_FIELDS] = {0};
    uint32_t count = 0;
    for (unsigned i = 0; i < TEXTURE_FIELDS; ++i) {
        const struct x3d_texture_field *field = &material_texture_fields[i];
        if ((field->material_types & (1U << type)) == 0) continue;
        const sulfur_x3d_field *mapping = sulfur_x3d_find_field(document, node->id, field->mapping);
        if (mapping != NULL && !x3d_version_four(conversion)) {
            return invalid_field(conversion, node, field->mapping, "Material texture mappings require X3D 4.0");
        }
        const char *name = mapping != NULL ? mapping->value.strings[0] : "";
        if (sources[i] != NULL || *name != '\0') {
            textures[count++] = (sulfur_x3d_material_texture){field->field, name,
                sources[i] != NULL ? sources[i]->id : UINT32_MAX};
        }
    }
    if (count != 0) {
        binding->textures = calloc(count, sizeof(*binding->textures));
        if (binding->textures == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        for (uint32_t i = 0; i < count; ++i) {
            char *mapping = strdup(textures[i].mapping);
            if (mapping == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            binding->textures[i] = textures[i];
            binding->textures[i].mapping = mapping;
            ++binding->texture_count;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status material_from_document(struct conversion *conversion, const sulfur_x3d_node *node, bool back,
    sulfur_mesh_material *material)
{
    const enum element type = material_type(node);
    *material = sulfur_mesh_material_default(type == X3D_PHYSICAL ? SULFUR_SHADING_PBR :
        type == X3D_UNLIT || node == NULL ? SULFUR_SHADING_UNLIT : SULFUR_SHADING_TRADITIONAL);
    material->color_encoding = SULFUR_COLOR_LINEAR;
    material->coverage_explicit = false;
    if (node == NULL) return SULFUR_STATUS_SUCCESS;

    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (type == X3D_MATERIAL || type == X3D_TWO_SIDED) {
        status = traditional_material(conversion, node, back, material);
    } else {
        const float transparency = document_number(conversion, node, "transparency", 0);
        if (transparency < 0 || transparency > 1) {
            return invalid_field(conversion, node, "transparency", "Expected a value between zero and one");
        }
        material->opacity = 1 - transparency;
        if (type == X3D_UNLIT) {
            material->emissive = document_vector(conversion, node, "emissiveColor", (sulfur_vec3f){1, 1, 1});
            material->diffuse = (sulfur_vec3f){0};
            material->ignore_shadows = true;
            material->unlit_emission_base = true;
        } else {
            material->diffuse = document_vector(conversion, node, "baseColor", (sulfur_vec3f){1, 1, 1});
            material->emissive = document_vector(conversion, node, "emissiveColor", (sulfur_vec3f){0});
            material->pbr.metallic = document_number(conversion, node, "metallic", 1);
            material->pbr.roughness = document_number(conversion, node, "roughness", 1);
            if (material->pbr.metallic < 0 || material->pbr.metallic > 1) {
                return invalid_field(conversion, node, "metallic", "Expected a value between zero and one");
            }
            if (material->pbr.roughness < 0 || material->pbr.roughness > 1) {
                return invalid_field(conversion, node, "roughness", "Expected a value between zero and one");
            }
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) return status;
    material->coverage = material->opacity < 1.f ? SULFUR_COVERAGE_BLENDED : SULFUR_COVERAGE_OPAQUE;
    if (type != X3D_TWO_SIDED) {
        const float scale = document_number(conversion, node, "normalScale", 1);
        const float occlusion = type == X3D_UNLIT ? 1 : document_number(conversion, node, "occlusionStrength", 1);
        if (!x3d_version_four(conversion)) {
            const sulfur_x3d_document *document = conversion->document;
            if (sulfur_x3d_find_field(document, node->id, "normalScale") != NULL ||
                sulfur_x3d_find_field(document, node->id, "occlusionStrength") != NULL) {
                return invalid_field(conversion, node, NULL, "Material normalScale and occlusionStrength require X3D 4.0");
            }
        }
        if (scale < 0) return invalid_field(conversion, node, "normalScale", "Expected a nonnegative value");
        if (occlusion < 0 || occlusion > 1) {
            return invalid_field(conversion, node, "occlusionStrength", "Expected a value between zero and one");
        }
        material->normal_map.strength = scale;
        material->normal_map.options |= SULFUR_MESH_MAP_STRENGTH;
        material->pbr.normal_strength = scale;
        material->pbr.occlusion_map.strength = occlusion;
        material->pbr.occlusion_map.options |= SULFUR_MESH_MAP_STRENGTH;
    }
    return sulfur_mesh_material_validate(material, 0);
}

static enum element primitive_type(const char *type)
{
    if (strcmp(type, "Box") == 0) {
        return X3D_BOX;
    }
    if (strcmp(type, "Sphere") == 0) {
        return X3D_SPHERE;
    }
    if (strcmp(type, "Cone") == 0) {
        return X3D_CONE;
    }
    if (strcmp(type, "Cylinder") == 0) {
        return X3D_CYLINDER;
    }
    return X3D_UNKNOWN;
}

static sulfur_status geometry_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    struct x3d_mesh *mesh)
{
    const enum element type = primitive_type(node->type);
    inspect_children(conversion, node);
    mesh->solid = document_boolean(conversion, node, "solid");
    if (type == X3D_BOX) {
        inspect_fields(conversion, node, "size solid");
        const sulfur_vec3f size = document_vector(conversion, node, "size", (sulfur_vec3f){2, 2, 2});
        if (size.x <= 0 || size.y <= 0 || size.z <= 0) {
            return invalid_field(conversion, node, "size", "Box dimensions must be positive");
        }
        return make_primitive(type, size, 0, 0, 64, 0, &mesh->primitive);
    }

    const char *radius_field = type == X3D_CONE ? "bottomRadius" : "radius";
    const float radius = document_number(conversion, node, radius_field, 1);
    if (radius <= 0) {
        return invalid_field(conversion, node, radius_field, "Radius must be positive");
    }
    if (type == X3D_SPHERE) {
        inspect_fields(conversion, node, "radius solid");
        return make_primitive(type, (sulfur_vec3f){0}, radius, 0, 64, 0, &mesh->primitive);
    }

    inspect_fields(conversion, node, type == X3D_CONE ? "bottomRadius height side bottom solid" :
        "radius height side top bottom solid");
    const float height = document_number(conversion, node, "height", 2);
    if (height <= 0) {
        return invalid_field(conversion, node, "height", "Height must be positive");
    }
    const uint32_t surfaces = (document_boolean(conversion, node, "side") ? SULFUR_REVOLVED_SIDE : 0) |
        (document_boolean(conversion, node, "bottom") ? SULFUR_REVOLVED_BOTTOM : 0) |
        (type == X3D_CYLINDER && document_boolean(conversion, node, "top") ? SULFUR_REVOLVED_TOP : 0);
    return surfaces == 0 ? SULFUR_STATUS_SUCCESS :
        make_primitive(type, (sulfur_vec3f){0}, radius, height, 64, surfaces, &mesh->primitive);
}

enum {
    X3D_IMAGE_SOURCE_BYTES = 16 << 20, X3D_IMAGE_DIMENSION = 4096,
};

static bool supported_texture(const sulfur_x3d_node *node)
{
    return strcmp(node->type, "ImageTexture") == 0 || strcmp(node->type, "PixelTexture") == 0;
}

static void bind_texture_image(struct composition *composition, uint32_t index, bool backdrop,
    struct x3d_binding *binding)
{
    binding->texture.image = binding->published.image = index;
    binding->texture.enabled = true;
    if (!backdrop) composition->images[index].backdrop_only = false;
}

static uint32_t find_texture_path(const struct composition *composition, const char *path)
{
    for (uint32_t i = 0; path != NULL && i < composition->image_count; ++i) {
        const char *cached = composition->images[i].path;
        if (cached != NULL && strcmp(cached, path) == 0) return i;
    }
    return UINT32_MAX;
}

static sulfur_status retain_texture_image(struct composition *composition, const asset_decoded_image *decoded,
    const char *path, bool backdrop, uint32_t *index)
{
    const uint32_t match = sulfur_image_find_equivalent(decoded->image,composition->image_count,
        sulfur_mesh_image_at,composition->images);
    if (match != UINT32_MAX) {
        sulfur_image_destroy(decoded->image);
        *index = match;
        return SULFUR_STATUS_SUCCESS;
    }
    size_t retained = composition->image_bytes;
    const size_t limit = composition->config->composition.max_image_bytes;
    const size_t path_bytes = path != NULL ? strlen(path) + 1 : 0;
    if (composition->image_count >= X3D_IMAGE_COUNT ||
        !sulfur_image_charge_retention(decoded->image,path_bytes,limit,&retained)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    char *name = path != NULL ? strdup(path) : NULL;
    if (path != NULL && name == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    composition->image_bytes = retained;
    *index = composition->image_count++;
    composition->images[*index] = (sulfur_mesh_image){.path = name, .image = decoded->image,
        .has_transparency = decoded->transparent, .backdrop_only = backdrop};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status resolve_texture_image(struct conversion *conversion, const sulfur_x3d_node *node,
    const sulfur_x3d_field *value, bool packed, bool backdrop, struct x3d_binding *binding)
{
    if (value == NULL || value->count == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    struct composition *composition = conversion->composition;
    sulfur_image_limits limits = {.max_dimension = X3D_IMAGE_DIMENSION, .max_source_bytes = X3D_IMAGE_SOURCE_BYTES,
        .max_decoded_bytes = 32U << 20, .max_temporary_bytes = 64U << 20, .max_jpeg_coefficient_bytes = 32U << 20,
        .retain_png_samples = true};
    const size_t retained_limit = composition->config->composition.max_image_bytes;
    if (retained_limit < limits.max_decoded_bytes) limits.max_decoded_bytes = retained_limit;
    if (packed) {
        const size_t available = composition->config->composition.max_image_bytes - composition->image_bytes;
        if (available < limits.max_decoded_bytes) limits.max_decoded_bytes = available;
        asset_decoded_image decoded = {0};
        uint32_t index;
        sulfur_status status = SULFUR_STATUS_INVALID_RANGE;
        if (limits.max_decoded_bytes >= 4 && composition->image_count < X3D_IMAGE_COUNT)
            status = sulfur_image_create_packed_u32(value->value.image.width,value->value.image.height,
                value->value.image.components,value->value.image.pixels,
                (size_t)value->value.image.width*value->value.image.height,true,&limits,&decoded.image);
        if (status == SULFUR_STATUS_SUCCESS)
            status = asset_image_info(decoded.image, &decoded.info, &decoded.transparent);
        if (status == SULFUR_STATUS_SUCCESS)
            status = retain_texture_image(composition, &decoded, NULL, backdrop, &index);
        if (status != SULFUR_STATUS_SUCCESS) {
            sulfur_image_destroy(decoded.image);
            if (status != SULFUR_STATUS_ALLOCATION_FAILED)
                conversion_diagnostic(conversion->diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, node, "image",
                    "PixelTexture exceeds configured dimension or decoded image limits");
            return status;
        }
        binding->texture_components = value->value.image.components;
        bind_texture_image(composition, index, backdrop, binding);
        return SULFUR_STATUS_SUCCESS;
    }
    size_t url_offset = 0;
    for (size_t f = node->first_field; !packed && f < node->first_field + node->field_count; ++f) {
        const sulfur_x3d_field *previous = sulfur_x3d_get_field(conversion->document,f);
        if (previous == value) break;
        const size_t length = strlen(previous->name);
        if (previous->type == SULFUR_X3D_MFSTRING && (strcmp(previous->name,"url") == 0 ||
            (length > 3 && strcmp(previous->name + length - 3,"Url") == 0))) url_offset += previous->count;
    }
    sulfur_x3d_document_diagnostic attempts[8];
    size_t attempt_count = 0, omitted = 0;
    uint32_t selected = UINT32_MAX;
    for (size_t i = 0; i < value->count; ++i) {
        const char *url = value->value.strings[i];
        const bool data = strncmp(url, "data:", 5) == 0;
        const bool legacy = composition->config->resolve_relative == NULL;
        if (legacy && !data) selected = find_texture_path(composition, url);
        if (selected != UINT32_MAX) break;

        sulfur_asset_location location = {0};
        sulfur_asset_resource resource = {0};
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        const char *identity = NULL;
        if (!data) {
            status = composition_resource(conversion, node, url_offset + i, limits.max_source_bytes, &resource, &location);
            if (status == SULFUR_STATUS_SUCCESS && resource.size == 0) status = SULFUR_STATUS_TRANSFER_FAILED;
            if (status == SULFUR_STATUS_SUCCESS) {
                identity = location.effective != NULL ? location.effective :
                    location.resolved != NULL ? location.resolved : legacy ? url : NULL;
                selected = find_texture_path(composition, identity);
            }
        }
        const bool retrieval = status != SULFUR_STATUS_SUCCESS;
        if (!retrieval && selected == UINT32_MAX && limits.max_decoded_bytes < 4) status = SULFUR_STATUS_INVALID_RANGE;
        if (status == SULFUR_STATUS_SUCCESS && selected == UINT32_MAX) {
            asset_decoded_image decoded;
            status = asset_image_decode_resource(&resource, data ? url : NULL, NULL, false, resource.size,
                composition->config->composition.max_transfer_bytes, &composition->transfer.used.bytes, &limits,
                &composition->deadline, &decoded);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = retain_texture_image(composition, &decoded, identity, backdrop, &selected);
                if (status != SULFUR_STATUS_SUCCESS) sulfur_image_destroy(decoded.image);
            }
        }
        sulfur_x3d_document_diagnostic attempt = {0};
        if (status != SULFUR_STATUS_SUCCESS && !data) resource_diagnostic_url(&attempt, &location, url);
        sulfur_asset_resource_release(&resource);
        if (status == SULFUR_STATUS_SUCCESS) break;
        const sulfur_status interruption = composition_status(composition);
        if (interruption != SULFUR_STATUS_SUCCESS) return interruption;
        if (status == SULFUR_STATUS_ALLOCATION_FAILED || status == SULFUR_STATUS_RESOURCE_BUSY) return status;
        const char *reason = location.failure_reason[0] != '\0' ? location.failure_reason : sulfur_status_string(status);
        if (attempt_count < sizeof(attempts)/sizeof(*attempts)) {
            char effective_url[sizeof(attempt.effective_url)];
            memcpy(effective_url,attempt.effective_url,sizeof(effective_url));
            conversion_diagnostic(&attempt,status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
                retrieval ? SULFUR_X3D_DIAGNOSTIC_IO : SULFUR_X3D_DIAGNOSTIC_RESOURCE_DECODING,
                node,value->name,reason);
            snprintf(attempt.effective_url,sizeof(attempt.effective_url),"%s",data ? "data URI" : effective_url);
            const char *source = x3d_document_url_source(conversion->document, node->id, value->name, &attempt);
            if (source != NULL) snprintf(attempt.source, sizeof(attempt.source), "%s", source);
            attempts[attempt_count++] = attempt;
        } else {
            ++omitted;
        }
    }
    sulfur_x3d_scene_info *info = &conversion->model->info;
    if (selected != UINT32_MAX) {
        binding->texture_components = asset_image_source_components(composition->images[selected].image);
        bind_texture_image(composition, selected, backdrop, binding);
    }
    for (size_t i = 0; i < attempt_count; ++i) {
        attempts[i].recovered = selected != UINT32_MAX;
        record_diagnostic(conversion->model, &attempts[i]);
    }
    info->dropped_diagnostic_count += omitted;
    return SULFUR_STATUS_SUCCESS;
}

static void texture_filters(struct conversion *conversion, const sulfur_x3d_node *properties, sulfur_mesh_map *map)
{
    const char *fields[] = {"magnificationFilter", "minificationFilter"};
    sulfur_texture_filter *filters[] = {&map->sampler.magnification, &map->sampler.minification};
    map->sampler.mipmapped = document_boolean(conversion, properties, "generateMipMaps");
    for (unsigned i = 0; i < 2; ++i) {
        const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document, properties->id, fields[i]);
        if (field == NULL || strcmp(field->value.strings[0], "DEFAULT") == 0) continue;
        const char *value = field->value.strings[0];
        if (token_in("NEAREST_PIXEL FASTEST", value)) {
            *filters[i] = SULFUR_TEXTURE_FILTER_NEAREST;
        } else if (token_in("AVG_PIXEL NICEST", value)) {
            *filters[i] = SULFUR_TEXTURE_FILTER_LINEAR;
        } else if (i == 1 && token_in("NEAREST_PIXEL_NEAREST_MIPMAP NEAREST_PIXEL_AVG_MIPMAP "
            "AVG_PIXEL_NEAREST_MIPMAP AVG_PIXEL_AVG_MIPMAP", value)) {
            *filters[i] = strncmp(value, "NEAREST", 7) == 0 ?
                SULFUR_TEXTURE_FILTER_NEAREST : SULFUR_TEXTURE_FILTER_LINEAR;
            map->sampler.mipmap = strstr(value, "_NEAREST_MIPMAP") != NULL ?
                SULFUR_TEXTURE_FILTER_NEAREST : SULFUR_TEXTURE_FILTER_LINEAR;
            map->sampler.mipmapped = true;
        } else {
            unsupported(conversion, properties, fields[i], "Unsupported texture filter");
        }
    }
    const unsigned nearest = SULFUR_MESH_MAP_NEAREST_U | SULFUR_MESH_MAP_NEAREST_V;
    if ((map->options & nearest) == nearest && (map->sampler.magnification != SULFUR_TEXTURE_FILTER_DEFAULT ||
        map->sampler.minification != SULFUR_TEXTURE_FILTER_DEFAULT || map->sampler.mipmapped)) {
        map->options &= ~nearest;
        if (map->sampler.magnification == SULFUR_TEXTURE_FILTER_DEFAULT) {
            map->sampler.magnification = SULFUR_TEXTURE_FILTER_NEAREST;
        }
        if (map->sampler.minification == SULFUR_TEXTURE_FILTER_DEFAULT) {
            map->sampler.minification = SULFUR_TEXTURE_FILTER_NEAREST;
        }
    }
}

static sulfur_status resolve_texture(struct conversion *conversion, const sulfur_x3d_node *node, bool backdrop)
{
    sulfur_x3d *model = conversion->model;
    struct x3d_binding *binding = &model->bindings[node->id];
    if (binding->texture_resolved) {
        if (!backdrop && binding->texture.enabled) conversion->composition->images[binding->texture.image].backdrop_only = false;
        return SULFUR_STATUS_SUCCESS;
    }
    binding->texture_resolved = true;
    binding->texture = sulfur_mesh_map_default();
    binding->texture.flip_v = true;
    binding->texture.wrap_u = document_boolean(conversion, node, "repeatS") ?
        SULFUR_TEXTURE_WRAP_REPEAT : SULFUR_TEXTURE_WRAP_CLAMP;
    binding->texture.wrap_v = document_boolean(conversion, node, "repeatT") ?
        SULFUR_TEXTURE_WRAP_REPEAT : SULFUR_TEXTURE_WRAP_CLAMP;
    const sulfur_x3d_document *document = conversion->document;
    const bool packed = strcmp(node->type, "PixelTexture") == 0;
    if (packed) binding->texture.options |= SULFUR_MESH_MAP_NEAREST_U | SULFUR_MESH_MAP_NEAREST_V;
    const char *field = packed ? "image" : "url";
    inspect_fields(conversion, node, packed ? "image repeatS repeatT description" : "url repeatS repeatT description load");
    const sulfur_x3d_node *properties = NULL;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document, node->first_child);
         child != NULL; child = sulfur_x3d_get_node(document, child->next_sibling)) {
        if (strcmp(child->type, "TextureProperties") != 0) {
            unsupported(conversion, child, NULL, "Unsupported texture child");
            continue;
        }
        const sulfur_x3d_node *resolved = resolved_node(conversion, child, "textureProperties", true);
        if (resolved == NULL) continue;
        if (properties != NULL) {
            return invalid_field(conversion, child, "containerField", "Texture has more than one TextureProperties node");
        }
        properties = resolved;
    }
    if (properties != NULL) {
        inspect_fields(conversion, properties, "boundaryModeR boundaryModeS boundaryModeT "
            "minificationFilter magnificationFilter generateMipMaps");
        texture_filters(conversion, properties, &binding->texture);
        inspect_children(conversion, properties);
        const char *names[] = {"boundaryModeS", "boundaryModeT"};
        sulfur_texture_wrap *wrap[] = {&binding->texture.wrap_u, &binding->texture.wrap_v};
        for (unsigned i = 0; i < 2; ++i) {
            const sulfur_x3d_field *mode = sulfur_x3d_find_field(document, properties->id, names[i]);
            *wrap[i] = SULFUR_TEXTURE_WRAP_REPEAT;
            if (mode == NULL || strcmp(mode->value.strings[0], "REPEAT") == 0) continue;
            if (strcmp(mode->value.strings[0], "CLAMP_TO_EDGE") == 0 ||
                strcmp(mode->value.strings[0], "CLAMP") == 0) {
                *wrap[i] = SULFUR_TEXTURE_WRAP_CLAMP;
            } else if (strcmp(mode->value.strings[0], "MIRRORED_REPEAT") == 0) {
                *wrap[i] = SULFUR_TEXTURE_WRAP_MIRRORED_REPEAT;
            } else {
                unsupported(conversion, properties, names[i], "Unsupported texture boundary mode");
            }
        }
    }
    if (!packed) {
        binding->image_binding = (sulfur_texture_resource){.image = UINT32_MAX,.sampler = binding->texture.sampler};
        binding->texture.texture = &binding->image_binding;
        binding->texture.options |= SULFUR_MESH_MAP_DYNAMIC_IMAGE;
    }
    if (!packed && !document_boolean(conversion,node,"load")) return SULFUR_STATUS_SUCCESS;
    const sulfur_status status = resolve_texture_image(conversion,node,
        sulfur_x3d_find_field(document,node->id,field),packed,backdrop,binding);
    if (!packed) binding->image_binding.image = binding->texture.image;
    if (status == SULFUR_STATUS_SUCCESS && binding->texture.enabled && binding->texture.sampler.mipmapped) {
        conversion->composition->images[binding->texture.image].material_mipmaps = true;
    }
    return status;
}

static sulfur_status apply_material_textures(struct conversion *conversion, const sulfur_x3d_node *node,
    sulfur_mesh_material *material)
{
    sulfur_x3d *model = conversion->model;
    const bool physical = material->shading == SULFUR_SHADING_PBR;
    const char *fields[] = {"diffuseTexture", "baseTexture", "ambientTexture", "specularTexture", "shininessTexture",
        "emissiveTexture", "normalTexture", "occlusionTexture", "metallicRoughnessTexture"};
    sulfur_mesh_map *maps[] = {&material->diffuse_map, &material->diffuse_map, &material->ambient_map,
        &material->specular_map, &material->shininess_map, &material->emissive_map,
        physical ? &material->pbr.normal_map : &material->normal_map, &material->pbr.occlusion_map,
        &material->pbr.metallic_map};
    for (unsigned i = 0; i < sizeof(fields) / sizeof(*fields); ++i) {
        const sulfur_x3d_material_texture *association = sulfur_x3d_get_material_texture(model, node->id, fields[i]);
        if (association == NULL || association->texture_node == UINT32_MAX) continue;
        const sulfur_x3d_node *texture = sulfur_x3d_get_node(conversion->document, association->texture_node);
        if (!supported_texture(texture)) {
            unsupported(conversion, texture, fields[i], "Unsupported material texture node");
            continue;
        }
        const sulfur_status status = resolve_texture(conversion,texture,false);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        sulfur_mesh_map loaded = model->bindings[texture->id].texture;
        if (*association->mapping != '\0') loaded.texcoord_name = association->mapping;
        if (!loaded.enabled && (loaded.options & SULFUR_MESH_MAP_DYNAMIC_IMAGE) == 0) continue;
        const float strength = maps[i]->strength;
        *maps[i] = loaded;
        maps[i]->strength = strength;
        if (i == 4) maps[i]->channel = SULFUR_TEXTURE_ALPHA;
        if (i == 6 && !physical) maps[i]->options |= SULFUR_MESH_MAP_STRENGTH;
        if (i == 7) {
            maps[i]->channel = SULFUR_TEXTURE_RED;
            maps[i]->options |= SULFUR_MESH_MAP_VALUE_RANGE;
            maps[i]->value_base = 1.f - strength;
            maps[i]->value_gain = strength;
        }
        if (i == 8) {
            maps[i]->channel = SULFUR_TEXTURE_BLUE;
            material->pbr.roughness_map = loaded;
            material->pbr.roughness_map.channel = SULFUR_TEXTURE_GREEN;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status add_material(struct conversion *conversion, const sulfur_mesh_material *description, uint32_t *index)
{
    sulfur_mesh_material *materials = grow(conversion->materials, conversion->material_count,
        &conversion->material_capacity, sizeof(*materials));
    if (materials == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    conversion->materials = materials;
    *index = conversion->material_count;
    materials[conversion->material_count++] = *description;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status resolve_material(struct conversion *conversion, const sulfur_x3d_node *node,
    uint32_t *material, uint32_t *back_material)
{
    sulfur_x3d_binding *binding = node == NULL ? NULL : &conversion->model->bindings[node->id].published;
    uint32_t *index = node == NULL ? &conversion->default_material : &binding->material;
    const enum element type = material_type(node);
    if (*index == UINT32_MAX) {
        if ((type == X3D_UNLIT || type == X3D_PHYSICAL) && !x3d_version_four(conversion)) {
            return invalid_field(conversion, node, NULL, "This material node requires X3D 4.0");
        }
        sulfur_mesh_material description, back;
        sulfur_status status = material_from_document(conversion, node, false, &description);
        if (status == SULFUR_STATUS_SUCCESS && type == X3D_TWO_SIDED) {
            status = material_from_document(conversion, node, true, &back);
        }
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (node != NULL) {
            const char *fields = type == X3D_TWO_SIDED ?
                "ambientIntensity diffuseColor emissiveColor specularColor shininess transparency separateBackColor "
                "backAmbientIntensity backDiffuseColor backEmissiveColor backSpecularColor backShininess backTransparency" :
                type == X3D_PHYSICAL ?
                "baseColor metallic roughness emissiveColor transparency normalScale occlusionStrength baseTextureMapping "
                "metallicRoughnessTextureMapping emissiveTextureMapping normalTextureMapping occlusionTextureMapping" :
                type == X3D_UNLIT ? "emissiveColor transparency normalScale emissiveTextureMapping normalTextureMapping" :
                "ambientIntensity diffuseColor emissiveColor specularColor shininess transparency normalScale occlusionStrength "
                "ambientTextureMapping diffuseTextureMapping emissiveTextureMapping specularTextureMapping shininessTextureMapping "
                "normalTextureMapping occlusionTextureMapping";
            inspect_fields(conversion, node, fields);
            status = material_textures(conversion, node, type);
            if (status == SULFUR_STATUS_SUCCESS) status = apply_material_textures(conversion, node, &description);
        }
        if (status == SULFUR_STATUS_SUCCESS) status = add_material(conversion, &description, index);
        if (status == SULFUR_STATUS_SUCCESS && type == X3D_TWO_SIDED) {
            const sulfur_x3d_field *separate = sulfur_x3d_find_field(conversion->document, node->id, "separateBackColor");
            if (separate != NULL && separate->value.boolean) {
                status = add_material(conversion, &back, &binding->back_material);
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    *material = *index;
    *back_material = binding != NULL ? binding->back_material : UINT32_MAX;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status appearance_coverage(struct conversion *conversion, const sulfur_x3d_node *node,
    sulfur_scene_material_coverage *coverage)
{
    const sulfur_x3d_document *document = conversion->document;
    const sulfur_x3d_field *mode = sulfur_x3d_find_field(document, node->id, "alphaMode");
    const sulfur_x3d_field *cutoff = sulfur_x3d_find_field(document, node->id, "alphaCutoff");
    if ((mode != NULL || cutoff != NULL) && !x3d_version_four(conversion)) {
        return invalid_field(conversion, node, mode != NULL ? "alphaMode" : "alphaCutoff", "Alpha coverage requires X3D 4.0");
    }
    *coverage = (sulfur_scene_material_coverage){.alpha_cutoff = document_number(conversion, node, "alphaCutoff", .5f)};
    if (coverage->alpha_cutoff < 0 || coverage->alpha_cutoff > 1) {
        return invalid_field(conversion, node, "alphaCutoff", "Expected a value between zero and one");
    }
    if (mode == NULL || strcmp(mode->value.strings[0], "AUTO") == 0) return SULFUR_STATUS_SUCCESS;
    const char *name = mode->value.strings[0];
    coverage->enabled = true;
    if (strcmp(name, "OPAQUE") == 0) {
        coverage->mode = SULFUR_COVERAGE_OPAQUE;
    } else if (strcmp(name, "MASK") == 0) {
        coverage->mode = SULFUR_COVERAGE_MASKED;
    } else if (strcmp(name, "BLEND") == 0) {
        coverage->mode = SULFUR_COVERAGE_BLENDED;
    } else {
        return invalid_field(conversion, node, "alphaMode", "Expected AUTO, OPAQUE, MASK or BLEND");
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool matching_material_textures(const struct x3d_binding *front, const struct x3d_binding *back)
{
    if (front->texture_count != back->texture_count) return false;
    for (uint32_t i = 0; i < front->texture_count; ++i) {
        const sulfur_x3d_material_texture a = front->textures[i], b = back->textures[i];
        if (strcmp(a.field, b.field) != 0 || strcmp(a.mapping, b.mapping) != 0 || a.texture_node != b.texture_node) {
            return false;
        }
    }
    return true;
}

static sulfur_status resolve_texture_transform(struct conversion *conversion, const sulfur_x3d_node *node)
{
    struct x3d_binding *binding = &conversion->model->bindings[node->id];
    if (binding->published.texture_transform == node->id) return SULFUR_STATUS_SUCCESS;
    inspect_fields(conversion, node, "center rotation scale translation mapping");
    inspect_children(conversion, node);
    const sulfur_x3d_document *document = conversion->document;
    if (!x3d_version_four(conversion) && sulfur_x3d_find_field(document, node->id, "mapping") != NULL) {
        return invalid_field(conversion, node, "mapping", "TextureTransform.mapping requires X3D 4.0");
    }
    sulfur_texture_transform transform = {.scale = {1, 1}};
    const char *fields[] = {"center", "scale", "translation"};
    sulfur_vec2f *vectors[] = {&transform.center, &transform.scale, &transform.offset};
    for (unsigned i = 0; i < 3; ++i) {
        const sulfur_x3d_field *field = sulfur_x3d_find_field(document, node->id, fields[i]);
        if (field != NULL) {
            *vectors[i] = (sulfur_vec2f){(float)field->value.numbers[0], (float)field->value.numbers[1]};
        }
    }
    const sulfur_x3d_field *rotation = sulfur_x3d_find_field(document, node->id, "rotation");
    const double radians = rotation != NULL ? rotation->value.numbers[0] * conversion->angle_unit : 0.0;
    if (!isfinite(radians) || fabs(radians) > FLT_MAX) {
        return invalid_field(conversion, node, "rotation", "Texture rotation must be finite in radians");
    }
    transform.rotation = (float)radians;
    if (!sulfur_texture_transform_valid(transform)) {
        return invalid_field(conversion, node, NULL, "Texture transform must have finite components");
    }
    const sulfur_mat3f matrix = sulfur_texture_transform_matrix(transform);
    if (!isfinite(matrix.m[2]) || !isfinite(matrix.m[5])) {
        return invalid_field(conversion, node, NULL, "Combined texture transform exceeds the supported range");
    }
    binding->uv_transform = transform;
    binding->published.texture_transform = node->id;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status resolve_acoustic_properties(struct conversion *conversion,const sulfur_x3d_node *node,
    struct x3d_binding *appearance)
{
    if (!x3d_version_four(conversion)) {
        unsupported(conversion,node,NULL,"AcousticProperties requires X3D 4.0");
        return SULFUR_STATUS_SUCCESS;
    }
    inspect_fields(conversion,node,"absorption diffuse specular refraction enabled description");
    inspect_children(conversion,node);
    const float absorption = document_number(conversion,node,"absorption",0);
    const float diffuse = document_number(conversion,node,"diffuse",0);
    const float refraction = document_number(conversion,node,"refraction",0);
    const float specular = document_number(conversion,node,"specular",0);
    struct x3d_binding *source = &conversion->model->bindings[node->id];
    source->acoustic_coefficients[0] = absorption;
    source->acoustic_coefficients[1] = diffuse;
    source->acoustic_coefficients[2] = refraction;
    source->acoustic_coefficients[3] = specular;
    appearance->acoustic_source = node->id;
    sulfur_audio_acoustic_material material;
    sulfur_status status = sulfur_audio_acoustic_material_from_coefficients(absorption,diffuse,refraction,specular,
        &material);
    if (status != SULFUR_STATUS_SUCCESS) {
        conversion_warning(conversion,node,NULL, "Acoustic coefficients do not fit the Audio energy budget",
                SULFUR_X3D_DIAGNOSTIC_FIELD, false);
        return SULFUR_STATUS_SUCCESS;
    }
    source->acoustic_authored = true;
    source->acoustic_enabled = document_boolean(conversion,node,"enabled");
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status resolve_appearance(struct conversion *conversion, const sulfur_x3d_node *appearance,
    sulfur_x3d_binding *target)
{
    if (appearance == NULL) {
        target->coverage.alpha_cutoff = .5f;
        return resolve_material(conversion, NULL, &target->material, &target->back_material);
    }
    struct x3d_binding *resource = &conversion->model->bindings[appearance->id];
    sulfur_x3d_binding *binding = &resource->published;
    if (binding->appearance == UINT32_MAX) {
        const sulfur_x3d_document *document = conversion->document;
        const sulfur_x3d_node *front = NULL, *back = NULL, *texture = NULL, *transform = NULL, *line = NULL, *acoustic = NULL;
        inspect_fields(conversion, appearance, "alphaMode alphaCutoff");
        sulfur_status status = appearance_coverage(conversion, appearance, &binding->coverage);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document, appearance->first_child);
             child != NULL; child = sulfur_x3d_get_node(document, child->next_sibling)) {
            if (metadata_node(child)) continue;
            if (strcmp(child->type,"AcousticProperties") == 0) {
                const sulfur_x3d_node *resolved = resolved_node(conversion,child,"acousticProperties",true);
                if (resolved != NULL && acoustic != NULL)
                    return invalid_field(conversion,child,"containerField","Appearance has more than one AcousticProperties node");
                if (resolved != NULL) acoustic = resolved;
                continue;
            }
            if (strcmp(child->type,"LineProperties") == 0) {
                const sulfur_x3d_node *resolved = resolved_node(conversion,child,"lineProperties",true);
                if (resolved != NULL && line != NULL)
                    return invalid_field(conversion,child,"containerField","Appearance has more than one LineProperties node");
                if (resolved != NULL) line = resolved;
                continue;
            }
            if (supported_texture(child)) {
                const sulfur_x3d_node *resolved = resolved_node(conversion, child, "texture", true);
                if (resolved != NULL && texture != NULL) {
                    return invalid_field(conversion, child, "containerField", "Appearance has more than one texture");
                }
                if (resolved != NULL) texture = resolved;
                continue;
            }
            if (strcmp(child->type, "TextureTransform") == 0) {
                const sulfur_x3d_node *resolved = resolved_node(conversion, child, "textureTransform", true);
                if (resolved != NULL && transform != NULL) {
                    return invalid_field(conversion, child, "containerField", "Appearance has more than one texture transform");
                }
                if (resolved != NULL) transform = resolved;
                continue;
            }
            if (material_type(child) == X3D_UNKNOWN) {
                unsupported(conversion, child, NULL, "Unsupported Appearance child");
                continue;
            }
            const bool is_back = child->container_field != NULL && strcmp(child->container_field, "backMaterial") == 0;
            const char *field = is_back ? "backMaterial" : "material";
            if (is_back && !x3d_version_four(conversion)) {
                return invalid_field(conversion, child, "containerField", "Appearance.backMaterial requires X3D 4.0");
            }
            const sulfur_x3d_node *resolved = resolved_node(conversion, child, field, true);
            if (resolved == NULL) continue;
            const sulfur_x3d_node **slot = is_back ? &back : &front;
            if (*slot != NULL) {
                return invalid_field(conversion, child, "containerField", "Appearance field has more than one material");
            }
            *slot = resolved;
        }
        if (acoustic != NULL) {
            status = resolve_acoustic_properties(conversion,acoustic,resource);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        if (line != NULL) {
            inspect_fields(conversion,line,"applied linetype linewidthScaleFactor");
            inspect_children(conversion,line);
            if (document_boolean(conversion,line,"applied")) {
                const sulfur_x3d_field *pattern = sulfur_x3d_find_field(document,line->id,"linetype");
                if (pattern != NULL && pattern->value.integers[0] != 1)
                    unsupported(conversion,line,"linetype","Line stipple is unavailable; using solid lines");
                resource->line_width = fmaxf(0,document_number(conversion,line,"linewidthScaleFactor",0));
            }
        }
        if (back != NULL && (front == NULL || material_type(front) != material_type(back) ||
            material_type(front) == X3D_TWO_SIDED)) {
            return invalid_field(conversion, appearance, "backMaterial", "Back material requires a front material of the same one-sided type");
        }
        status = resolve_material(conversion, front, &binding->material, &binding->back_material);
        if (status == SULFUR_STATUS_SUCCESS && back != NULL) {
            uint32_t unused;
            status = resolve_material(conversion, back, &binding->back_material, &unused);
            if (status == SULFUR_STATUS_SUCCESS && !matching_material_textures(
                &conversion->model->bindings[front->id], &conversion->model->bindings[back->id])) {
                return invalid_field(conversion, appearance, "backMaterial", "Front and back textures and mappings must match");
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (transform != NULL) {
            status = resolve_texture_transform(conversion, transform);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            binding->texture_transform = transform->id;
        }
        resource->source_material = front != NULL ? front->id : UINT32_MAX;
        if (texture != NULL) {
            binding->texture = texture->id;
            const enum element type = material_type(front);
            const char *primary = type == X3D_PHYSICAL ? "baseTexture" :
                type == X3D_UNLIT ? "emissiveTexture" : "diffuseTexture";
            const sulfur_x3d_material_texture *dedicated = front != NULL ?
                sulfur_x3d_get_material_texture(conversion->model, front->id, primary) : NULL;
            if (dedicated == NULL || dedicated->texture_node == UINT32_MAX) {
                status = resolve_texture(conversion,texture,false);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                const struct x3d_binding *source = &conversion->model->bindings[texture->id];
                sulfur_mesh_map map = source->texture;
                if (!x3d_version_four(conversion)) {
                    map.options |= SULFUR_MESH_MAP_REPLACE_BY_COMPONENTS;
                    if (map.enabled) {
                        map.replaces_color = source->texture_components >= 3;
                        map.replaces_alpha = (source->texture_components % 2) == 0;
                    }
                }
                resource->texture = map;
                binding->image = map.image;
            }
        }
        binding->appearance = appearance->id;
    }
    target->material = binding->material;
    target->back_material = binding->back_material;
    target->appearance = binding->appearance;
    target->coverage = binding->coverage;
    target->texture = binding->texture;
    target->image = binding->image;
    target->texture_transform = binding->texture_transform;
    return SULFUR_STATUS_SUCCESS;
}

enum x3d_property { X3D_COORD, X3D_NORMAL, X3D_COLOR, X3D_TEXCOORD, X3D_PROPERTY_COUNT };

struct x3d_geometry_type {
    const char *name, *index, *counts, *fields;
    sulfur_mesh_input_topology topology;
    uint32_t face_size;
};

#define SURFACE_FIELDS "ccw solid colorPerVertex normalPerVertex"
static const struct x3d_geometry_type geometry_types[] = {
    {"IndexedFaceSet", "coordIndex", NULL, SURFACE_FIELDS " coordIndex normalIndex colorIndex texCoordIndex convex creaseAngle",
        SULFUR_MESH_INPUT_POLYGONS, 0},
    {"TriangleSet", NULL, NULL, SURFACE_FIELDS, SULFUR_MESH_INPUT_TRIANGLES, 3},
    {"IndexedTriangleSet", "index", NULL, SURFACE_FIELDS " index", SULFUR_MESH_INPUT_TRIANGLES, 3},
    {"TriangleStripSet", NULL, "stripCount", SURFACE_FIELDS " stripCount", SULFUR_MESH_INPUT_TRIANGLE_STRIP, 0},
    {"IndexedTriangleStripSet", "index", NULL, SURFACE_FIELDS " index", SULFUR_MESH_INPUT_TRIANGLE_STRIP, 0},
    {"TriangleFanSet", NULL, "fanCount", SURFACE_FIELDS " fanCount", SULFUR_MESH_INPUT_TRIANGLE_FAN, 0},
    {"IndexedTriangleFanSet", "index", NULL, SURFACE_FIELDS " index", SULFUR_MESH_INPUT_TRIANGLE_FAN, 0},
    {"QuadSet", NULL, NULL, SURFACE_FIELDS, SULFUR_MESH_INPUT_POLYGONS, 4},
    {"IndexedQuadSet", "index", NULL, SURFACE_FIELDS " index", SULFUR_MESH_INPUT_POLYGONS, 4},
    {"IndexedLineSet", "coordIndex", NULL, "coordIndex colorIndex colorPerVertex", SULFUR_MESH_INPUT_LINE_STRIP, 0},
    {"LineSet", NULL, "vertexCount", "vertexCount", SULFUR_MESH_INPUT_LINE_STRIP, 0},
    {"PointSet", NULL, NULL, "", SULFUR_MESH_INPUT_POINTS, 1},
};
#undef SURFACE_FIELDS

static const struct x3d_geometry_type *explicit_geometry(const char *type)
{
    for (size_t i = 0; i < sizeof(geometry_types) / sizeof(*geometry_types); ++i) {
        if (strcmp(type, geometry_types[i].name) == 0) {
            return &geometry_types[i];
        }
    }
    return NULL;
}

enum { X3D_GEOMETRY_ITEMS = 2000000, X3D_POLYGON_CORNERS = 65536 };

static const char *const property_names[] = {"coord", "normal", "color", "texCoord"};
static const char *const property_fields[] = {"point", "vector", "color", "point"};
static const char *const property_indices[] = {NULL, "normalIndex", "colorIndex", "texCoordIndex"};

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

static sulfur_status geometry_limit(struct conversion *conversion, const sulfur_x3d_node *node, const char *field,
    const char *reason)
{
    conversion_diagnostic(conversion->diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, node, field, reason);
    return SULFUR_STATUS_INVALID_RANGE;
}

static sulfur_status geometry_properties(struct conversion *conversion, const sulfur_x3d_node *node, bool surface,
    bool allow_coordinates, struct x3d_property_input properties[static X3D_PROPERTY_COUNT])
{
    const sulfur_x3d_document *document = conversion->document;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document, node->first_child); child != NULL;
         child = sulfur_x3d_get_node(document, child->next_sibling)) {
        const char *type = child->type;
        unsigned kind;
        if (allow_coordinates && (strcmp(type, "Coordinate") == 0 || strcmp(type, "CoordinateDouble") == 0)) {
            kind = X3D_COORD;
        } else if (strcmp(type, "Color") == 0 || strcmp(type, "ColorRGBA") == 0) {
            kind = X3D_COLOR;
        } else if (surface && strcmp(type, "Normal") == 0) {
            kind = X3D_NORMAL;
        } else if (surface && (strcmp(type, "TextureCoordinate") == 0 || strcmp(type, "MultiTextureCoordinate") == 0)) {
            kind = X3D_TEXCOORD;
        } else if (strcmp(type,"FogCoordinate") == 0) {
            continue;
        } else {
            unsupported(conversion, child, NULL, "Unsupported geometry property");
            continue;
        }
        const sulfur_x3d_node *resolved = resolved_node(conversion, child, property_names[kind], true);
        if (resolved == NULL) {
            continue;
        }
        struct x3d_property_input *property = &properties[kind];
        if (property->node != NULL || property->texcoord_group != NULL) {
            return invalid_field(conversion, child, "containerField", "Geometry has more than one property in this field");
        }
        if (kind == X3D_TEXCOORD && strcmp(resolved->type,"MultiTextureCoordinate") == 0) {
            property->texcoord_group = resolved;
            inspect_fields(conversion,resolved,"");
            const sulfur_x3d_node *first = sulfur_x3d_get_node(document,resolved->first_child);
            if (first == NULL) continue;
            if (strcmp(first->type,"TextureCoordinate") != 0) {
                unsupported(conversion,first,NULL,"Unsupported texture coordinate set");
                continue;
            }
            resolved = resolved_node(conversion,first,"texCoord",true);
            if (resolved == NULL) continue;
        }
        property->node = resolved;
        if (kind == X3D_TEXCOORD && !x3d_version_four(conversion) &&
            sulfur_x3d_find_field(document, resolved->id, "mapping") != NULL) {
            return invalid_field(conversion, resolved, "mapping", "TextureCoordinate.mapping requires X3D 4.0");
        }
        inspect_fields(conversion, resolved, kind == X3D_TEXCOORD ? "point mapping" : property_fields[kind]);
        inspect_children(conversion, resolved);
        property->values = kind == X3D_COORD && conversion->edited_points != NULL ? conversion->edited_points :
            sulfur_x3d_find_field(document, resolved->id, property_fields[kind]);
        if (property->values != NULL && property->values->count > X3D_GEOMETRY_ITEMS) {
            return geometry_limit(conversion, resolved, property_fields[kind], "Geometry attribute exceeds the item limit");
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static uint32_t attribute_count(const struct x3d_property_input *property)
{
    return property->values == NULL ? 0 : (uint32_t)property->values->count;
}

static sulfur_status geometry_indices(struct conversion *conversion, const sulfur_x3d_node *node,
    const sulfur_x3d_field *index, struct x3d_property_input *property)
{
    if (property->index == NULL || property->index->count == 0) {
        property->index = NULL;
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_x3d_field *attribute = property->index;
    if (property->node == NULL) {
        return invalid_field(conversion, node, attribute->name, "Attribute indices require an authored property");
    }
    if (attribute->count > X3D_GEOMETRY_ITEMS) {
        return geometry_limit(conversion, node, attribute->name, "Geometry index count exceeds the item limit");
    }
    if (property->per_vertex && attribute->count < index->count) {
        return invalid_field(conversion, node, attribute->name, "Too few indices for the coordinate corners");
    }
    for (size_t i = 0; i < attribute->count; ++i) {
        const int32_t value = attribute->value.integers[i];
        if (property->per_vertex && i < index->count &&
            (value == -1) != (index->value.integers[i] == -1)) {
            return invalid_field(conversion, node, attribute->name, "Attribute separators must match coordIndex");
        }
        if ((value < 0 || (uint32_t)value >= attribute_count(property)) &&
            !(property->per_vertex && value == -1)) {
            return invalid_field(conversion, node, attribute->name, "Attribute index is out of range");
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status geometry_topology(struct conversion *conversion, const sulfur_x3d_node *node,
    const struct x3d_geometry_type *type, struct x3d_property_input properties[static X3D_PROPERTY_COUNT],
    struct x3d_topology_input *out)
{
    const sulfur_x3d_document *document = conversion->document;
    const bool polygons = type->topology == SULFUR_MESH_INPUT_POLYGONS;
    const bool split = type->face_size == 0;
    const bool lines = type->topology == SULFUR_MESH_INPUT_LINE_STRIP;
    const bool closed_faces = polygons && split;
    const sulfur_x3d_field *index = conversion->edited_indices != NULL ? conversion->edited_indices :
        type->index == NULL ? NULL : sulfur_x3d_find_field(document, node->id, type->index);
    const sulfur_x3d_field *counts = type->counts == NULL ? NULL : sulfur_x3d_find_field(document, node->id, type->counts);
    const uint32_t positions = attribute_count(&properties[X3D_COORD]);
    const size_t available = type->index != NULL ? (index == NULL ? 0 : index->count) : positions;
    const uint32_t minimum = lines ? 2 : 3;
    const char *field = type->index != NULL ? type->index : type->counts;
    if (available > X3D_GEOMETRY_ITEMS || (counts != NULL && counts->count > X3D_GEOMETRY_ITEMS)) {
        return geometry_limit(conversion, node, field, "Geometry index count exceeds the item limit");
    }
    const size_t raw_count = split ? available : available - available % type->face_size;
    for (unsigned kind = X3D_NORMAL; kind < X3D_PROPERTY_COUNT; ++kind) {
        struct x3d_property_input *property = &properties[kind];
        if (property->per_vertex && property->index != NULL && property->index->count != 0 && index == NULL) {
            return invalid_field(conversion, node, property->index->name, "Attribute indices require coordIndex");
        }
        sulfur_status status = geometry_indices(conversion, node, index, property);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (property->index != NULL) {
            const size_t count = property->per_vertex ? raw_count : property->index->count;
            property->packed_indices = calloc(count, sizeof(*property->packed_indices));
            if (count != 0 && property->packed_indices == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            if (!property->per_vertex) {
                for (size_t i = 0; i < count; ++i) {
                    property->packed_indices[i] = (uint32_t)property->index->value.integers[i];
                }
            }
        }
    }
    if (raw_count != 0) {
        out->vertices = malloc(raw_count * sizeof(*out->vertices));
        const size_t max_runs = polygons && !split ? raw_count / type->face_size :
            counts != NULL ? counts->count : split && index != NULL ? raw_count / (minimum + 1) + 1 : 0;
        out->sizes = max_runs == 0 ? NULL : malloc(max_runs * sizeof(*out->sizes));
        if (out->vertices == NULL || (max_runs != 0 && out->sizes == NULL)) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    uint32_t first = 0;
    for (size_t i = 0; i < raw_count; ++i) {
        const int32_t value = index == NULL ? (int32_t)i : index->value.integers[i];
        if (value < 0 && !(split && value == -1)) {
            return invalid_field(conversion, node, field, "Invalid negative coordinate index");
        }
        if (value >= 0) {
            if ((uint32_t)value >= positions) {
                return invalid_field(conversion, node, field, "Coordinate index is out of range");
            }
            out->vertices[out->count] = (uint32_t)value;
            for (unsigned kind = X3D_NORMAL; kind < X3D_PROPERTY_COUNT; ++kind) {
                struct x3d_property_input *property = &properties[kind];
                if (property->per_vertex && property->index != NULL) {
                    property->packed_indices[out->count] = (uint32_t)property->index->value.integers[i];
                }
            }
            ++out->count;
        }
        if (!split || index == NULL || (value != -1 && i + 1 < raw_count)) {
            continue;
        }
        if (polygons && out->count-first > X3D_POLYGON_CORNERS+1U)
            return geometry_limit(conversion,node,field,"Polygon exceeds the corner limit");
        const uint32_t size = out->count - first;
        if (size < minimum) {
            return invalid_field(conversion, node, field, "Empty or undersized polygon, strip, fan or polyline");
        }
        if (polygons && size > X3D_POLYGON_CORNERS &&
            !(closed_faces && size == X3D_POLYGON_CORNERS + 1U &&
              out->vertices[first] == out->vertices[out->count - 1U])) {
            return geometry_limit(conversion, node, field, "Polygon exceeds the corner limit");
        }
        out->sizes[out->runs++] = size;
        out->largest_run = out->largest_run > size ? out->largest_run : size;
        out->faces += polygons ? 1 : size - minimum + 1;
        first = out->count;
    }
    if (counts != NULL) {
        uint32_t consumed = 0;
        for (size_t i = 0; i < counts->count; ++i) {
            const int32_t size = counts->value.integers[i];
            if (size < (int32_t)minimum || (uint32_t)size > out->count - consumed) {
                return invalid_field(conversion, node, field, "Run count is too small or exceeds the available coordinates");
            }
            consumed += (uint32_t)size;
            out->sizes[out->runs++] = (uint32_t)size;
            out->largest_run = out->largest_run > (uint32_t)size ? out->largest_run : (uint32_t)size;
            out->faces += (uint32_t)size - minimum + 1;
        }
        out->count = consumed;
    } else if (type->counts != NULL) {
        out->count = 0;
    }
    if (type->face_size != 0) {
        out->faces = out->count / type->face_size;
        if (polygons) {
            for (uint32_t i = 0; i < out->faces; ++i) {
                out->sizes[i] = type->face_size;
            }
            out->runs = out->faces;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_vec3d coordinate_value(const double *values)
{
    return (sulfur_vec3d){values[0], values[1], values[2]};
}

static sulfur_status rebased_positions(struct conversion *conversion, const struct x3d_topology_input *topology,
    const struct x3d_property_input *property, struct x3d_mesh *mesh)
{
    const sulfur_status status = sulfur_mesh_rebase_f64_to_f32(property->values->value.numbers,
        attribute_count(property), topology->vertices, topology->count, &mesh->origin, property->data);
    if (status == SULFUR_STATUS_SUCCESS) {
        mesh->rebased = true;
    } else if (status == SULFUR_STATUS_INVALID_RANGE || status == SULFUR_STATUS_INVALID_ARGUMENT) {
        return invalid_field(conversion, property->node, "point", status == SULFUR_STATUS_INVALID_RANGE ?
            "CoordinateDouble local range exceeds FP32 mesh positions" : "Distinct CoordinateDouble points collapse in FP32");
    }
    return status;
}

static sulfur_status pack_geometry_property(struct conversion *conversion, const sulfur_x3d_node *node, unsigned kind,
    const struct x3d_topology_input *topology, uint32_t face_count, struct x3d_property_input *property,
    struct x3d_mesh *mesh)
{
    if (property->node == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    const uint32_t count = attribute_count(property);
    const uint32_t index_count = property->index == NULL ? 0 : property->per_vertex ? topology->count : face_count;
    if (kind != X3D_COORD && !property->per_vertex &&
        (property->index == NULL ? count : property->index->count) < face_count) {
        return invalid_field(conversion, node, property_names[kind], "Too few attributes for the faces or polylines");
    }
    if (kind != X3D_COORD && property->per_vertex && property->index == NULL) {
        for (uint32_t i = 0; i < topology->count; ++i) {
            if (topology->vertices[i] >= count) {
                if (kind == X3D_TEXCOORD && conversion->composition->config->recover_malformed_assets) {
                    conversion_warning(conversion,node,"texCoord", "Generated texture coordinates because the authored array was too short",
                        SULFUR_X3D_DIAGNOSTIC_FIELD, true);
                    property->node = NULL;
                    return SULFUR_STATUS_SUCCESS;
                }
                return invalid_field(conversion, node, property_names[kind], "Too few attributes for the referenced coordinates");
            }
        }
    }
    const size_t strides[] = {sizeof(sulfur_vec3f), sizeof(sulfur_vec3f), sizeof(sulfur_vec4f), sizeof(sulfur_vec2f)};
    property->data = calloc(count, strides[kind]);
    if (property->data == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    property->attribute = (sulfur_mesh_attribute){.data = property->data, .byte_count = count * strides[kind],
        .stride = strides[kind], .count = count,
        .rate = !property->per_vertex ? SULFUR_MESH_ATTRIBUTE_FACE :
            index_count != 0 ? SULFUR_MESH_ATTRIBUTE_CORNER : SULFUR_MESH_ATTRIBUTE_VERTEX,
        .indices = property->packed_indices, .index_count = index_count};
    if (kind == X3D_COORD && property->values->type == SULFUR_X3D_MFVEC3D) {
        if (conversion->edited_origin == NULL) {
            return rebased_positions(conversion, topology, property, mesh);
        }
        mesh->origin = *conversion->edited_origin;
        mesh->rebased = true;
    }
    const unsigned tuple = property->values->tuple_size;
    for (uint32_t i = 0; i < count; ++i) {
        const double *value = property->values->value.numbers + (size_t)i * tuple;
        switch (kind) {
        case X3D_COORD: {
            const sulfur_vec3f point = {(float)(value[0] - mesh->origin.x),
                (float)(value[1] - mesh->origin.y), (float)(value[2] - mesh->origin.z)};
            if (!isfinite(point.x) || !isfinite(point.y) || !isfinite(point.z)) {
                return invalid_field(conversion, property->node, "point", "Coordinate exceeds the finite FP32 mesh range");
            }
            ((sulfur_vec3f *)property->data)[i] = point;
            break;
        }
        case X3D_NORMAL: {
            sulfur_vec3d normal;
            if (sulfur_vec3d_normalize(coordinate_value(value), &normal) != SULFUR_STATUS_SUCCESS) {
                return invalid_field(conversion, property->node, "vector", "Normal must be finite and nonzero");
            }
            ((sulfur_vec3f *)property->data)[i] = (sulfur_vec3f){(float)normal.x, (float)normal.y, (float)normal.z};
            break;
        }
        case X3D_COLOR:
            ((sulfur_vec4f *)property->data)[i] =
                (sulfur_vec4f){(float)value[0], (float)value[1], (float)value[2], tuple == 4 ? (float)value[3] : 1};
            break;
        case X3D_TEXCOORD:
            ((sulfur_vec2f *)property->data)[i] = (sulfur_vec2f){(float)value[0], (float)value[1]};
            break;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status additional_texcoords(struct conversion *conversion, const sulfur_x3d_node *node,
    const struct x3d_topology_input *topology, const struct x3d_property_input *primary, struct x3d_mesh *mesh,
    sulfur_mesh_input_attribute_set **sets, uint32_t *count)
{
    if (primary->texcoord_group == NULL) return SULFUR_STATUS_SUCCESS;
    const sulfur_x3d_document *document = conversion->document;
    const sulfur_x3d_node *first = sulfur_x3d_get_node(document,primary->texcoord_group->first_child);
    uint32_t capacity = 0;
    for (const sulfur_x3d_node *child = first != NULL ? sulfur_x3d_get_node(document,first->next_sibling) : NULL;
        child != NULL; child = sulfur_x3d_get_node(document,child->next_sibling)) {
        ++capacity;
    }
    if (capacity == 0) return SULFUR_STATUS_SUCCESS;
    const size_t limit = 256U << 20;
    if (capacity > limit/sizeof(**sets)) return SULFUR_STATUS_INVALID_RANGE;
    size_t bytes = (size_t)capacity*sizeof(**sets);
    *sets = calloc(capacity,sizeof(**sets));
    if (*sets == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    const sulfur_x3d_node *child = sulfur_x3d_get_node(document,first->next_sibling);
    for (uint32_t i = 1; child != NULL; ++i, child = sulfur_x3d_get_node(document,child->next_sibling)) {
        if (strcmp(child->type,"TextureCoordinate") != 0) {
            unsupported(conversion,child,NULL,"Unsupported texture coordinate set");
            continue;
        }
        const sulfur_x3d_node *source = resolved_node(conversion,child,"texCoord",true);
        if (source == NULL) continue;
        const sulfur_x3d_field *mapping = sulfur_x3d_find_field(document,source->id,"mapping");
        if (mapping != NULL && !x3d_version_four(conversion)) {
            return invalid_field(conversion,source,"mapping","TextureCoordinate.mapping requires X3D 4.0");
        }
        inspect_fields(conversion,source,"point mapping");
        inspect_children(conversion,source);
        struct x3d_property_input property = {.node = source,.per_vertex = true,.index = primary->index,
            .packed_indices = primary->packed_indices,.values = sulfur_x3d_find_field(document,source->id,"point")};
        const size_t values = property.values != NULL ? property.values->count : 0;
        if (values == 0 || values > X3D_GEOMETRY_ITEMS || values > (limit-bytes)/sizeof(sulfur_vec2f)) {
            return geometry_limit(conversion,source,"point","Invalid additional texture coordinate count");
        }
        if (property.packed_indices != NULL) {
            for (uint32_t j = 0; j < topology->count; ++j) {
                if (property.packed_indices[j] >= values) {
                    return invalid_field(conversion,source,"point","Texture coordinate index exceeds this set");
                }
            }
        }
        const sulfur_status status = pack_geometry_property(conversion,node,X3D_TEXCOORD,topology,
            topology->faces,&property,mesh);
        if (status != SULFUR_STATUS_SUCCESS) {
            free(property.data);
            return status;
        }
        if (property.attribute.data != NULL) {
            (*sets)[(*count)++] = (sulfur_mesh_input_attribute_set){.kind = SULFUR_MESH_TEXCOORD,.set = i,
                .attribute = property.attribute,.name = mapping != NULL ? mapping->value.strings[0] : NULL};
            bytes += values*sizeof(sulfur_vec2f);
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status default_polygon_texcoords(const struct x3d_topology_input *topology,
    const struct x3d_property_input *positions, struct x3d_property_input *texcoords)
{
    const sulfur_vec3f *points = positions->data;
    const uint32_t count = attribute_count(positions);
    sulfur_vec2f *uv = calloc(count, sizeof(*uv));
    if (uv == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_status status = sulfur_geometry_planar_texcoords_f32(points,count,topology->vertices,topology->count,uv);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(uv);
        return status;
    }
    texcoords->data = uv;
    texcoords->attribute = (sulfur_mesh_attribute){.data = uv, .count = count, .byte_count = count * sizeof(*uv)};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status apply_fog_depths(struct conversion *conversion, const sulfur_x3d_node *node, sulfur_mesh *mesh)
{
    const sulfur_x3d_node *fog = NULL;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(conversion->document,node->first_child);
        child != NULL; child = sulfur_x3d_get_node(conversion->document,child->next_sibling)) {
        if (strcmp(child->type,"FogCoordinate") != 0) continue;
        const sulfur_x3d_node *resolved = resolved_node(conversion,child,"fogCoord",true);
        if (resolved == NULL) continue;
        if (fog != NULL) return invalid_field(conversion,child,"containerField","Expected only one FogCoordinate");
        fog = resolved;
    }
    if (fog == NULL) return SULFUR_STATUS_SUCCESS;
    struct x3d_binding *binding = conversion->edited_geometry_binding != NULL ? conversion->edited_geometry_binding :
        &conversion->model->bindings[node->id];
    binding->published.fog_coord = fog->id;
    inspect_fields(conversion,fog,"depth");
    inspect_children(conversion,fog);
    const sulfur_x3d_field *depth = sulfur_x3d_find_field(conversion->document,fog->id,"depth");
    if (depth == NULL || depth->count == 0 || mesh == NULL) return SULFUR_STATUS_SUCCESS;
    if (depth->count > X3D_GEOMETRY_ITEMS) return geometry_limit(conversion,fog,"depth","Too many fog coordinates");
    sulfur_mesh_mappings maps;
    sulfur_status status = sulfur_mesh_get_mappings(mesh,&maps);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (maps.attribute_origins == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    float *values = malloc((size_t)maps.vertex_count*sizeof(*values));
    if (values == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    for (uint32_t i = 0; i < maps.vertex_count; ++i) {
        const uint32_t source = maps.attribute_origins[i].position;
        const double value = depth->value.numbers[source < depth->count ? source : depth->count-1];
        if (!(value >= 0 && value <= 1)) {
            status = invalid_field(conversion,fog,"depth","Fog coordinates must be in [0,1]");
            break;
        }
        values[i] = (float)value;
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_mesh_set_fog_depths(mesh,values,maps.vertex_count);
    free(values);
    return status;
}

static sulfur_status publish_geometry_attributes(struct conversion *conversion, const sulfur_x3d_node *node,
    bool surface, bool solid, const struct x3d_property_input properties[static X3D_PROPERTY_COUNT], struct x3d_mesh *mesh)
{
    sulfur_x3d_binding *binding = conversion->edited_geometry_binding != NULL ?
        &conversion->edited_geometry_binding->published : &conversion->model->bindings[node->id].published;
    binding->coord = properties[X3D_COORD].node != NULL ? properties[X3D_COORD].node->id : UINT32_MAX;
    binding->normal = properties[X3D_NORMAL].node != NULL ? properties[X3D_NORMAL].node->id : UINT32_MAX;
    binding->color = properties[X3D_COLOR].node != NULL ? properties[X3D_COLOR].node->id : UINT32_MAX;
    binding->texcoord = properties[X3D_TEXCOORD].node != NULL ? properties[X3D_TEXCOORD].node->id : UINT32_MAX;
    if (mesh->explicit_mesh == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_mesh_edit edit;
    const sulfur_status status = sulfur_mesh_get_edit(mesh->explicit_mesh, &edit);
    if (status == SULFUR_STATUS_SUCCESS) {
        mesh->asset = *sulfur_mesh_view(mesh->explicit_mesh);
        edit.sections[0].double_sided = surface && !solid;
        edit.sections[0].single_sided = surface && !edit.sections[0].double_sided;
        edit.sections[0].vertex_color_replaces_diffuse = mesh->asset.colors != NULL;
        edit.sections[0].vertex_alpha_replaces_opacity =
            properties[X3D_COLOR].values != NULL && properties[X3D_COLOR].values->tuple_size == 4;
        edit.sections[0].unlit_uses_emissive = !surface;
    }
    return status;
}

enum x3d_planar_type {
    X3D_PLANAR_NONE, X3D_ARC_2D, X3D_ARC_CLOSE_2D, X3D_CIRCLE_2D, X3D_DISK_2D,
    X3D_POLYLINE_2D, X3D_POLYPOINT_2D, X3D_RECTANGLE_2D, X3D_TRIANGLE_SET_2D,
};

static enum x3d_planar_type planar_geometry(const char *name)
{
    static const char *const names[] = {"Arc2D", "ArcClose2D", "Circle2D", "Disk2D",
        "Polyline2D", "Polypoint2D", "Rectangle2D", "TriangleSet2D"};
    for (unsigned i = 0; i < sizeof(names) / sizeof(*names); ++i) {
        if (strcmp(name, names[i]) == 0) return i + 1;
    }
    return X3D_PLANAR_NONE;
}

static size_t generated_geometry_budget(const struct conversion *conversion)
{
    return conversion->composition->config->composition.max_geometry_bytes -
        conversion->composition->geometry_bytes - conversion->model->geometry_bytes;
}

static sulfur_status build_generated_geometry(struct conversion *conversion, const sulfur_x3d_node *node,
    const sulfur_mesh_batch *batch, bool surface, struct x3d_mesh *mesh)
{
    const size_t budget = generated_geometry_budget(conversion);
    if (budget <= sizeof(*mesh)) {
        return geometry_limit(conversion, node, NULL, "Generated geometry exceeds the composition limit");
    }
    const sulfur_mesh_build_options options = {.limits = {.max_indices = X3D_GEOMETRY_ITEMS,
        .max_retained_bytes = budget - sizeof(*mesh), .max_temporary_bytes = 256U << 20},
        .normals = SULFUR_MESH_NORMAL_KEEP, .deduplication = SULFUR_MESH_DEDUP_SOURCE,
        .preserve_position_ids = true, .retain_attribute_origins = true, .reject_degenerate_primitives = true};
    sulfur_status status = sulfur_mesh_build(batch, &options, NULL, 0, NULL, 0, &mesh->explicit_mesh);
    if (status == SULFUR_STATUS_SUCCESS) {
        struct x3d_property_input properties[X3D_PROPERTY_COUNT] = {0};
        status = publish_geometry_attributes(conversion, node, surface, mesh->solid, properties, mesh);
    } else if (status == SULFUR_STATUS_INVALID_RANGE) {
        status = geometry_limit(conversion, node, NULL, "Generated geometry exceeds mesh limits or coordinate precision");
    }
    return status;
}

static sulfur_status planar_vertices(struct conversion *conversion, const sulfur_x3d_node *node,
    enum x3d_planar_type type, struct x3d_mesh *mesh)
{
    const bool triangles = type == X3D_TRIANGLE_SET_2D;
    const bool points = type == X3D_POLYPOINT_2D;
    const char *field = triangles ? "vertices" : points ? "point" : "lineSegments";
    inspect_fields(conversion, node, triangles ? "vertices solid" : field);
    const sulfur_x3d_field *data = sulfur_x3d_find_field(conversion->document, node->id, field);
    size_t count = data != NULL ? data->count : 0;
    if (triangles) count -= count % 3;
    if (count < (points ? 1U : 2U)) return SULFUR_STATUS_SUCCESS;
    if (count > X3D_GEOMETRY_ITEMS / (triangles || points ? 1U : 2U) ||
        count > generated_geometry_budget(conversion) / sizeof(sulfur_vec3f)) {
        return geometry_limit(conversion, node, field, "Planar coordinates exceed the geometry limit");
    }
    sulfur_vec3f *positions = calloc(count, sizeof(*positions));
    sulfur_vec2f *uv = triangles ? calloc(count, sizeof(*uv)) : NULL;
    uint32_t *indices = triangles ? calloc(count, sizeof(*indices)) : NULL;
    if (positions == NULL || (triangles && (uv == NULL || indices == NULL))) {
        free(indices);
        free(uv);
        free(positions);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (size_t i = 0; i < count; ++i) {
        positions[i] = (sulfur_vec3f){(float)data->value.numbers[2 * i], (float)data->value.numbers[2 * i + 1], 0};
    }
    uint32_t corners = triangles ? 0 : (uint32_t)count;
    for (uint32_t i = 0; triangles && i < count; i += 3) {
        const sulfur_vec3f a = positions[i], b = positions[i + 1], c = positions[i + 2];
        const double cross = ((double)b.x - a.x) * ((double)c.y - a.y) - ((double)b.y - a.y) * ((double)c.x - a.x);
        if (cross == 0) continue;
        const double x = fmin(a.x, fmin(b.x, c.x)), y = fmin(a.y, fmin(b.y, c.y));
        const double extent = fmax(fmax(a.x, fmax(b.x, c.x)) - x, fmax(a.y, fmax(b.y, c.y)) - y);
        for (uint32_t j = i; j < i + 3; ++j) {
            uv[j] = (sulfur_vec2f){(float)((positions[j].x - x) / extent), (float)((positions[j].y - y) / extent)};
        }
        indices[corners++] = i;
        indices[corners++] = i + (cross > 0 ? 1U : 2U);
        indices[corners++] = i + (cross > 0 ? 2U : 1U);
    }
    const sulfur_vec3f normal = {0, 0, 1};
    const sulfur_mesh_batch batch = {.positions = {positions, count * sizeof(*positions), .count = (uint32_t)count},
        .normals = {triangles ? &normal : NULL, sizeof(normal), .count = triangles, .rate = SULFUR_MESH_ATTRIBUTE_CONSTANT},
        .texcoords = {uv, count * sizeof(*uv), .count = triangles ? (uint32_t)count : 0},
        .topology = triangles ? SULFUR_MESH_INPUT_TRIANGLES : points ? SULFUR_MESH_INPUT_POINTS : SULFUR_MESH_INPUT_LINE_STRIP,
        .vertices = indices, .corner_count = corners, .material = UINT32_MAX};
    const sulfur_status status = corners != 0 ? build_generated_geometry(conversion, node, &batch, triangles, mesh) :
        SULFUR_STATUS_SUCCESS;
    free(indices);
    free(uv);
    free(positions);
    return status;
}

static sulfur_status planar_circular(struct conversion *conversion, const sulfur_x3d_node *node,
    enum x3d_planar_type type, struct x3d_mesh *mesh)
{
    enum { TURN_SEGMENTS = 128 };
    const double turn = 2 * SULFUR_MATH_PI_F64;
    const bool disk = type == X3D_DISK_2D, closed_arc = type == X3D_ARC_CLOSE_2D;
    inspect_fields(conversion, node, disk ? "innerRadius outerRadius solid" :
        closed_arc ? "radius startAngle endAngle closureType solid" :
        type == X3D_ARC_2D ? "radius startAngle endAngle" : "radius");
    const char *radius_field = disk ? "outerRadius" : "radius";
    const double radius = document_number(conversion, node, radius_field, 1);
    const double inner = disk ? document_number(conversion, node, "innerRadius", 0) : 0;
    if (!(radius >= 1e-12f && radius <= 1e12f)) {
        return invalid_field(conversion, node, radius_field, "Radius is outside the supported positive range");
    }
    if (!(inner >= 0 && inner <= radius) || (inner != 0 && inner < 1e-12f)) {
        return invalid_field(conversion, node, "innerRadius", "Inner radius must be within the disk radius range");
    }
    const bool arc = closed_arc || type == X3D_ARC_2D;
    const sulfur_x3d_field *from = sulfur_x3d_find_field(conversion->document, node->id, "startAngle");
    const sulfur_x3d_field *to = sulfur_x3d_find_field(conversion->document, node->id, "endAngle");
    const double start = from != NULL ? from->value.numbers[0] * conversion->angle_unit : 0;
    const double end = to != NULL ? to->value.numbers[0] * conversion->angle_unit : turn / 4;
    const double difference = end - start;
    if (!isfinite(difference)) return invalid_field(conversion, node, "endAngle", "Arc angle must be finite");
    double sweep = arc && difference != 0 && fabs(difference) < turn ? difference : turn;
    if (sweep < 0) sweep += turn;
    const bool full = sweep >= turn - 1e-6;
    if (full) sweep = turn;
    const uint32_t segments = (uint32_t)fmax(closed_arc ? 3 : 1, ceil(sweep / turn * TURN_SEGMENTS - 1e-5));
    const sulfur_x3d_field *closure = sulfur_x3d_find_field(conversion->document, node->id, "closureType");
    const bool chord = closure != NULL && strcmp(closure->value.strings[0], "CHORD") == 0;
    if (closure != NULL && !chord && strcmp(closure->value.strings[0], "PIE") != 0) {
        return invalid_field(conversion, node, "closureType", "Expected PIE or CHORD");
    }
    if ((disk && (float)inner < (float)radius) || (closed_arc && (!chord || full) && sweep >= 1e-7)) {
        const double first = arc ? remainder(start, turn) : 0;
        const sulfur_primitive_disk_desc sector = {.inner_radius = (float)inner, .outer_radius = (float)radius,
            .radial_segments = 1, .angular_segments = segments, .start_angle = first, .end_angle = first + sweep};
        return sulfur_primitive_disk_xy(&sector, NULL, &mesh->primitive);
    }

    sulfur_vec2f coordinates[TURN_SEGMENTS + 1], uv[TURN_SEGMENTS + 2];
    sulfur_vec3f positions[TURN_SEGMENTS + 2];
    const sulfur_status status = sulfur_circle_arc_sample_f32((float)radius, arc ? start : 0, sweep, segments, coordinates);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const uint32_t arc_count = segments + !full;
    for (uint32_t i = 0; i < arc_count; ++i) {
        positions[i] = (sulfur_vec3f){coordinates[i].x, coordinates[i].y, 0};
        uv[i] = (sulfur_vec2f){.5f + .5f * coordinates[i].x / (float)radius, .5f + .5f * coordinates[i].y / (float)radius};
    }
    uint32_t count = arc_count;
    if (closed_arc && !chord) {
        positions[count] = (sulfur_vec3f){0};
        uv[count++] = (sulfur_vec2f){.5f, .5f};
    }
    const sulfur_vec3f normal = {0, 0, 1};
    const sulfur_mesh_batch batch = {.positions = {positions, count * sizeof(*positions), .count = count},
        .normals = {closed_arc ? &normal : NULL, sizeof(normal), .count = closed_arc, .rate = SULFUR_MESH_ATTRIBUTE_CONSTANT},
        .texcoords = {closed_arc ? uv : NULL, count * sizeof(*uv), .count = closed_arc ? count : 0},
        .topology = closed_arc ? SULFUR_MESH_INPUT_POLYGONS : full ? SULFUR_MESH_INPUT_LINE_LOOP : SULFUR_MESH_INPUT_LINE_STRIP,
        .corner_count = count, .polygon_sizes = closed_arc ? &count : NULL, .polygon_count = closed_arc,
        .material = UINT32_MAX};
    return build_generated_geometry(conversion, node, &batch, closed_arc, mesh);
}

static sulfur_status planar_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    enum x3d_planar_type type, struct x3d_mesh *mesh)
{
    inspect_children(conversion, node);
    mesh->geometry_type = node->type;
    const sulfur_x3d_field *solid = sulfur_x3d_find_field(conversion->document, node->id, "solid");
    mesh->solid = solid != NULL && solid->value.boolean;
    if (type == X3D_RECTANGLE_2D) {
        inspect_fields(conversion, node, "size solid");
        const sulfur_x3d_field *size = sulfur_x3d_find_field(conversion->document, node->id, "size");
        const float width = size != NULL ? (float)size->value.numbers[0] : 2;
        const float height = size != NULL ? (float)size->value.numbers[1] : 2;
        if (!(width >= 1e-12f && width <= 1e12f && height >= 1e-12f && height <= 1e12f)) {
            return invalid_field(conversion, node, "size", "Rectangle dimensions are outside the supported positive range");
        }
        const sulfur_primitive_plane_desc desc = {.width = width, .height = height, .x_segments = 1, .y_segments = 1,
            .normal = {0, 0, 1}, .up = {0, 1, 0}};
        return sulfur_primitive_plane(&desc, NULL, &mesh->primitive);
    }
    return type <= X3D_DISK_2D ? planar_circular(conversion, node, type, mesh) : planar_vertices(conversion, node, type, mesh);
}

struct x3d_polygon_report {
    struct conversion *conversion;
    const sulfur_x3d_node *node;
    bool failed;
};

static void report_polygon(uint32_t face, const sulfur_polygon_result *result, bool omitted, void *user)
{
    if ((result->failure == SULFUR_POLYGON_VALID && !result->removed_closing_vertex) ||
        result->failure == SULFUR_POLYGON_CANCELLED) {
        return;
    }
    struct x3d_polygon_report *report = user;
    char reason[192];
    snprintf(reason, sizeof(reason), "Face %u %s%s", face + 1U, omitted ? "omitted: " : "",
        result->failure == SULFUR_POLYGON_VALID ? "recovered by removing its redundant closing corner" :
            sulfur_polygon_failure_string(result->failure));
    if (omitted) {
        conversion_warning(report->conversion, report->node, "coordIndex", reason, SULFUR_X3D_DIAGNOSTIC_FIELD, false);
    } else if (result->failure == SULFUR_POLYGON_VALID) {
        sulfur_x3d_document_diagnostic diagnostic;
        conversion_diagnostic(&diagnostic, SULFUR_X3D_DIAGNOSTIC_FIELD, report->node, "coordIndex", reason);
        diagnostic_source_at(&diagnostic, report->conversion->document, report->node);
        diagnostic.recovered = true;
        record_diagnostic(report->conversion->model, &diagnostic);
    } else {
        const bool resource = result->failure == SULFUR_POLYGON_WORK_LIMIT ||
            result->failure == SULFUR_POLYGON_MEMORY_LIMIT || result->failure == SULFUR_POLYGON_ALLOCATION_FAILED ||
            result->failure == SULFUR_POLYGON_INDEX_CAPACITY;
        conversion_diagnostic(report->conversion->diagnostic, resource ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
            SULFUR_X3D_DIAGNOSTIC_FIELD, report->node, "coordIndex", reason);
        if (report->conversion->diagnostic != NULL) {
            diagnostic_source_at(report->conversion->diagnostic, report->conversion->document, report->node);
        }
        report->failed = true;
    }
}

static bool conversion_cancelled(void *user)
{
    return composition_status(user) != SULFUR_STATUS_SUCCESS;
}

static bool geometry_field_has_route(const sulfur_x3d_document *document,const sulfur_x3d_node *node,const char *name)
{
    if (node == NULL || node->def == NULL || name == NULL) return false;
    const uint32_t scope = x3d_document_name_scope(document,node->id);
    const uint32_t count = sulfur_x3d_get_info(document)->node_count;
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_x3d_node *statement = sulfur_x3d_get_node(document,i);
        if (strcmp(statement->type,"ROUTE") != 0 || x3d_document_name_scope(document,i) != scope) continue;
        const sulfur_x3d_field *target = sulfur_x3d_find_field(document,i,"toNode");
        const sulfur_x3d_field *field = sulfur_x3d_find_field(document,i,"toField");
        if (target != NULL && field != NULL && strcmp(target->raw,node->def) == 0) {
            const char *to = strncmp(field->raw,"set_",4) == 0 ? field->raw+4 : field->raw;
            if (strcmp(to,name) == 0) return true;
        }
    }
    return false;
}

static bool coordinate_requires_script(const sulfur_x3d_document *document,const sulfur_x3d_node *coordinate)
{
    return geometry_field_has_route(document,coordinate,"point");
}

static sulfur_status explicit_mesh_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    const struct x3d_geometry_type *type, struct x3d_mesh *mesh)
{
    const bool polygons = type->topology == SULFUR_MESH_INPUT_POLYGONS;
    const bool ifs = polygons && type->face_size == 0;
    const bool lines = type->topology == SULFUR_MESH_INPUT_LINE_STRIP;
    const bool surface = !lines && type->topology != SULFUR_MESH_INPUT_POINTS;
    struct x3d_property_input properties[X3D_PROPERTY_COUNT] = {0};
    struct x3d_topology_input topology = {0};
    inspect_fields(conversion, node, type->fields);
    sulfur_status status = geometry_properties(conversion, node, surface, true, properties);
    for (unsigned kind = 0; kind < X3D_PROPERTY_COUNT; ++kind) {
        properties[kind].per_vertex = true;
    }
    const bool vertex_normals = document_boolean(conversion, node, "normalPerVertex");
    properties[X3D_NORMAL].per_vertex = !polygons || vertex_normals;
    properties[X3D_COLOR].per_vertex = !(polygons || (lines && type->index != NULL)) ||
        document_boolean(conversion, node, "colorPerVertex");
    if (ifs || (lines && type->index != NULL)) {
        for (unsigned kind = X3D_NORMAL; kind < X3D_PROPERTY_COUNT; ++kind) {
            if (ifs || kind == X3D_COLOR) {
                properties[kind].index = sulfur_x3d_find_field(conversion->document, node->id, property_indices[kind]);
            }
        }
    }
    const bool runtime_build = conversion->edited_geometry_binding != NULL;
    mesh->animated_polygon = ifs && (runtime_build ||
        (conversion->composition->config->allow_nonplanar_polygons &&
         coordinate_requires_script(conversion->document,properties[X3D_COORD].node)));
    mesh->reverse_winding = surface && !document_boolean(conversion, node, "ccw");
    mesh->script_geometry = !runtime_build &&
        (ifs || lines || strcmp(type->name,"IndexedTriangleFanSet") == 0 ||
            strcmp(type->name,"IndexedTriangleStripSet") == 0) &&
        type->index != NULL && properties[X3D_COORD].node != NULL &&
        strcmp(properties[X3D_COORD].node->type,"Coordinate") == 0 &&
        (geometry_field_has_route(conversion->document,node,type->index) ||
            ((lines || attribute_count(&properties[X3D_COORD]) == 0) &&
                coordinate_requires_script(conversion->document,properties[X3D_COORD].node)));
    if (status == SULFUR_STATUS_SUCCESS && !mesh->script_geometry && !runtime_build &&
        x3d_document_dependency_depth(conversion->document,node->id) != 0 &&
        attribute_count(&properties[X3D_COORD]) == 0 &&
        coordinate_requires_script(conversion->document,properties[X3D_COORD].node)) {
        conversion_warning(conversion,node,type->index,"Prototype geometry requires coordinate data from Script",
            SULFUR_X3D_DIAGNOSTIC_DEFERRED_EXECUTION, false);
    } else if (status == SULFUR_STATUS_SUCCESS &&
        (!mesh->script_geometry || attribute_count(&properties[X3D_COORD]) != 0)) {
        status = geometry_topology(conversion, node, type, properties, &topology);
    }
    const uint32_t face_count = lines ? topology.runs : topology.faces;
    const double pi = 3.141592653589793;
    const bool shared_surface_vertices = type->index != NULL || type->face_size == 0;
    const double crease = ifs ? document_number(conversion, node, "creaseAngle", 0) :
        vertex_normals && shared_surface_vertices ? pi : 0;
    if (status == SULFUR_STATUS_SUCCESS && crease < 0) {
        status = invalid_field(conversion, node, "creaseAngle", "Crease angle must be nonnegative");
    }
    const uint64_t available_bytes = conversion->composition->config->composition.max_geometry_bytes -
        conversion->composition->geometry_bytes - conversion->model->geometry_bytes;
    if (status == SULFUR_STATUS_SUCCESS && topology.count != 0 && available_bytes <= sizeof(*mesh)) {
        status = geometry_limit(conversion, node, NULL, "Generated X3D geometry exceeds the composition limit");
    }
    sulfur_mesh_input_attribute_set *sets = NULL;
    uint32_t set_count = 0;
    if (status == SULFUR_STATUS_SUCCESS && topology.count != 0) {
        for (unsigned kind = 0; kind < X3D_PROPERTY_COUNT && status == SULFUR_STATUS_SUCCESS; ++kind) {
            status = pack_geometry_property(conversion, node, kind, &topology, face_count, &properties[kind], mesh);
        }
        if (status == SULFUR_STATUS_SUCCESS && surface && properties[X3D_TEXCOORD].node == NULL) {
            status = default_polygon_texcoords(&topology, &properties[X3D_COORD], &properties[X3D_TEXCOORD]);
        }
        if (status == SULFUR_STATUS_SUCCESS && lines && (mesh->script_geometry || runtime_build ||
            conversion->composition->config->recover_malformed_assets ||
            x3d_document_dependency_depth(conversion->document,node->id) != 0)) {
            const sulfur_vec3f *points = properties[X3D_COORD].attribute.data;
            const sulfur_vec3f first = points[topology.vertices[0]];
            bool collapsed = true;
            for (uint32_t i = 1; i < topology.count && collapsed; ++i) {
                const sulfur_vec3f next = points[topology.vertices[i]];
                collapsed = first.x == next.x && first.y == next.y && first.z == next.z;
            }
            if (collapsed) {
                if (!mesh->script_geometry && !runtime_build)
                    conversion_warning(conversion,node,type->index, "Line geometry has no nonzero segments in the authored state",
                        SULFUR_X3D_DIAGNOSTIC_FIELD, false);
                topology.count = 0;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && topology.count != 0) {
            status = additional_texcoords(conversion,node,&topology,&properties[X3D_TEXCOORD],mesh,&sets,&set_count);
        }
        if (status == SULFUR_STATUS_SUCCESS && topology.count != 0) {
            sulfur_mesh_batch batch = {.positions = properties[X3D_COORD].attribute,
                .normals = properties[X3D_NORMAL].attribute, .colors = properties[X3D_COLOR].attribute,
                .texcoords = properties[X3D_TEXCOORD].attribute, .vertices = topology.vertices,
                .corner_count = topology.count, .polygon_sizes = polygons ? topology.sizes : NULL,
                .polygon_count = polygons ? topology.runs : 0, .topology = type->topology, .material = UINT32_MAX,
                .attribute_sets = sets,.attribute_set_count = set_count,
                .reverse_winding = mesh->reverse_winding};
            if (!polygons && type->face_size == 0) {
                batch.run_sizes = topology.sizes;
                batch.run_count = topology.runs;
                batch.map_faces_to_runs = lines;
                if (batch.colors.data != NULL && batch.colors.rate == SULFUR_MESH_ATTRIBUTE_FACE) {
                    batch.colors.rate = SULFUR_MESH_ATTRIBUTE_RUN;
                }
            }
            const sulfur_x3d_config *config = conversion->composition->config;
            struct x3d_polygon_report polygon_report = {conversion, node, false};
            const sulfur_mesh_build_options options = {.limits = {.max_polygon_size = X3D_POLYGON_CORNERS + ifs,
                    .max_retained_bytes = (size_t)(available_bytes - sizeof(*mesh)), .max_temporary_bytes = 256U << 20},
                .normals = !surface || properties[X3D_NORMAL].node != NULL ? SULFUR_MESH_NORMAL_KEEP :
                    crease > 0 ? SULFUR_MESH_NORMAL_MISSING_SMOOTH : SULFUR_MESH_NORMAL_MISSING_FLAT,
                .crease_radians = fmin(crease, pi),
                .polygon_policy = config->allow_nonplanar_polygons ? SULFUR_POLYGON_NONPLANAR : SULFUR_POLYGON_PLANAR,
                .skip_invalid_polygon_faces = ifs && config->skip_invalid_polygon_faces,
                .recover_polygon_closure = ifs,
                .report_polygon = ifs ? report_polygon : NULL, .polygon_user = &polygon_report,
                .polygon_cancelled = conversion_cancelled, .polygon_cancel_user = conversion->composition,
                .deduplication = SULFUR_MESH_DEDUP_SOURCE, .combine_sections = true,
                .preserve_position_ids = true, .retain_attribute_origins = true};
            status = sulfur_mesh_build(&batch, &options, NULL, 0, NULL, 0, &mesh->explicit_mesh);
            if (status == SULFUR_STATUS_RESOURCE_BUSY) {
                status = composition_status(conversion->composition);
            }
            if (lines && status == SULFUR_STATUS_INVALID_ARGUMENT && conversion->composition->config->recover_malformed_assets) {
                conversion_warning(conversion,node,type->index, "Skipped invalid line geometry",
                    SULFUR_X3D_DIAGNOSTIC_FIELD, false);
                status = SULFUR_STATUS_SUCCESS;
            }
            if (!polygon_report.failed && (status == SULFUR_STATUS_INVALID_ARGUMENT || status == SULFUR_STATUS_INVALID_RANGE)) {
                conversion_diagnostic(conversion->diagnostic, SULFUR_X3D_DIAGNOSTIC_FIELD, node,
                    type->index != NULL ? type->index : type->counts,
                    polygons ? "Cannot build polygon mesh: check attribute indices and mesh limits" :
                    "Cannot build geometry: check degenerate elements, coordinate precision, and mesh limits");
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) status = apply_fog_depths(conversion,node,mesh->explicit_mesh);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = publish_geometry_attributes(conversion, node, surface, document_boolean(conversion, node, "solid"), properties, mesh);
        if (status == SULFUR_STATUS_SUCCESS && mesh->explicit_mesh == NULL && (mesh->script_geometry || runtime_build)) {
            mesh->sections[0] = (sulfur_mesh_section){.topology = lines ? SULFUR_MESH_LINES : SULFUR_MESH_TRIANGLES,
                .unlit_uses_emissive = !surface};
            mesh->asset.sections = mesh->sections;
            mesh->asset.section_count = 1;
        }
    }
    mesh->geometry_type = type->name;
    for (unsigned kind = 0; kind < X3D_PROPERTY_COUNT; ++kind) {
        free(properties[kind].data);
        free(properties[kind].packed_indices);
    }
    for (uint32_t set = 0; set < set_count; ++set) free((void *)sets[set].attribute.data);
    free(sets);
    free(topology.vertices);
    free(topology.sizes);
    return status;
}

static sulfur_status elevation_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    struct x3d_mesh *mesh)
{
    inspect_fields(conversion, node, "ccw solid colorPerVertex normalPerVertex creaseAngle height xDimension zDimension xSpacing zSpacing");
    const sulfur_x3d_document *document = conversion->document;
    const sulfur_x3d_field *x = sulfur_x3d_find_field(document, node->id, "xDimension");
    const sulfur_x3d_field *z = sulfur_x3d_find_field(document, node->id, "zDimension");
    const sulfur_x3d_field *height = sulfur_x3d_find_field(document, node->id, "height");
    const int32_t columns = x != NULL ? x->value.integers[0] : 0;
    const int32_t rows = z != NULL ? z->value.integers[0] : 0;
    if (columns < 0 || rows < 0) {
        return invalid_field(conversion, node, columns < 0 ? "xDimension" : "zDimension",
            "Grid dimensions must be nonnegative");
    }
    const float spacing_x = document_number(conversion, node, "xSpacing", 1);
    const float spacing_z = document_number(conversion, node, "zSpacing", 1);
    if (!(spacing_x > 0 && spacing_z > 0)) {
        return invalid_field(conversion, node, !(spacing_x > 0) ? "xSpacing" : "zSpacing",
            "Grid spacing must be greater than zero");
    }
    const double crease = document_number(conversion, node, "creaseAngle", 0) * conversion->angle_unit;
    if (!isfinite(crease) || crease < 0) {
        return invalid_field(conversion, node, "creaseAngle", "Crease angle must be finite and nonnegative");
    }
    struct x3d_property_input properties[X3D_PROPERTY_COUNT] = {0};
    sulfur_status status = geometry_properties(conversion, node, true, false, properties);
    if (status != SULFUR_STATUS_SUCCESS || columns < 2 || rows < 2) {
        return status;
    }
    const uint64_t count = (uint64_t)columns * (uint32_t)rows;
    const uint64_t cells = (uint64_t)(columns - 1) * (uint32_t)(rows - 1);
    if (count > X3D_GEOMETRY_ITEMS || cells * 6 > X3D_GEOMETRY_ITEMS) {
        return geometry_limit(conversion, node, "height", "Grid exceeds the geometry item limit");
    }
    if (height == NULL || height->count != count) {
        return invalid_field(conversion, node, "height", "Height count must match xDimension times zDimension");
    }
    const size_t available = conversion->composition->config->composition.max_geometry_bytes -
        conversion->composition->geometry_bytes - conversion->model->geometry_bytes;
    if (available <= sizeof(*mesh) || cells * 6 * sizeof(uint32_t) > available - sizeof(*mesh)) {
        return geometry_limit(conversion, node, "height", "Grid indices exceed the composition geometry limit");
    }

    float *samples = malloc((size_t)count * sizeof(*samples));
    if (samples == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (size_t i = 0; i < count; ++i) {
        samples[i] = (float)height->value.numbers[i];
    }
    const sulfur_elevation_frame frame = {.column = {1,0,0}, .row = {0,0,1}, .up = {0,1,0}};
    const sulfur_primitive_elevation_desc grid = {.samples = samples, .sample_count = (size_t)count,
        .columns = (uint32_t)columns, .rows = (uint32_t)rows, .spacing_x = spacing_x, .spacing_z = spacing_z,
        .height_scale = 1, .diagonal = SULFUR_ELEVATION_DIAGONAL_BACKWARD, .frame = &frame,
        .reverse_winding = !document_boolean(conversion, node, "ccw"), .retain_sources = true,
        .topology_only = true, .max_working_bytes = 64U << 20};
    sulfur_primitive_mesh *primitive = NULL;
    status = sulfur_primitive_elevation_grid(&grid, NULL, &primitive);
    free(samples);
    if (status == SULFUR_STATUS_INVALID_ARGUMENT || status == SULFUR_STATUS_INVALID_RANGE) {
        return geometry_limit(conversion, node, "height", "Grid exceeds coordinate precision or working memory limits");
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    sulfur_mesh_section section;
    sulfur_mesh_asset grid_asset;
    status = sulfur_mesh_asset_from_primitive(primitive, &section, 1, &grid_asset);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_primitive_mesh_destroy(primitive);
        return status;
    }
    const uint32_t corners = grid_asset.index_count, triangles = corners / 3U;
    const struct x3d_topology_input topology = {.vertices = primitive->indices, .count = corners};
    properties[X3D_NORMAL].per_vertex = document_boolean(conversion, node, "normalPerVertex");
    properties[X3D_COLOR].per_vertex = document_boolean(conversion, node, "colorPerVertex");
    properties[X3D_TEXCOORD].per_vertex = true;
    for (unsigned kind = X3D_NORMAL; kind < X3D_PROPERTY_COUNT && status == SULFUR_STATUS_SUCCESS; ++kind) {
        status = pack_geometry_property(conversion, node, kind, &topology, (uint32_t)cells, &properties[kind], mesh);
        sulfur_mesh_attribute *attribute = &properties[kind].attribute;
        if (status == SULFUR_STATUS_SUCCESS && attribute->data != NULL && attribute->rate == SULFUR_MESH_ATTRIBUTE_FACE) {
            attribute->indices = primitive->source_cells;
            attribute->index_count = triangles;
        }
    }
    sulfur_mesh_input_attribute_set *sets = NULL;
    uint32_t set_count = 0;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = additional_texcoords(conversion,node,&topology,&properties[X3D_TEXCOORD],mesh,&sets,&set_count);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const uint32_t vertices = primitive->geometry.vertex_count;
        const sulfur_mesh_attribute positions = {.data = primitive->positions,
            .byte_count = vertices * sizeof(*primitive->positions), .stride = sizeof(*primitive->positions),
            .count = vertices};
        const sulfur_mesh_attribute default_uv = {.data = grid_asset.texcoords,
            .byte_count = vertices * sizeof(*grid_asset.texcoords), .count = vertices};
        const sulfur_mesh_batch batch = {.positions = positions,
            .normals = properties[X3D_NORMAL].attribute, .colors = properties[X3D_COLOR].attribute,
            .texcoords = properties[X3D_TEXCOORD].node != NULL ? properties[X3D_TEXCOORD].attribute : default_uv,
            .attribute_sets = sets,.attribute_set_count = set_count,
            .vertices = primitive->indices, .corner_count = corners, .face_ids = primitive->source_cells,
            .face_count = triangles, .topology = SULFUR_MESH_INPUT_TRIANGLES, .group = section.group, .material = UINT32_MAX};
        const sulfur_mesh_build_options options = {.limits = {.max_indices = X3D_GEOMETRY_ITEMS,
                .max_retained_bytes = available - sizeof(*mesh), .max_temporary_bytes = 256U << 20},
            .normals = properties[X3D_NORMAL].node != NULL ? SULFUR_MESH_NORMAL_KEEP :
                crease > 0 ? SULFUR_MESH_NORMAL_MISSING_SMOOTH : SULFUR_MESH_NORMAL_MISSING_FLAT,
            .crease_radians = fmin(crease, SULFUR_MATH_PI_F64), .deduplication = SULFUR_MESH_DEDUP_SOURCE,
            .preserve_position_ids = true, .retain_attribute_origins = true};
        status = sulfur_mesh_build(&batch, &options, NULL, 0, NULL, 0, &mesh->explicit_mesh);
        if (status == SULFUR_STATUS_INVALID_RANGE) {
            status = geometry_limit(conversion, node, "height", "Grid exceeds coordinate precision or mesh limits");
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) status = apply_fog_depths(conversion,node,mesh->explicit_mesh);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = publish_geometry_attributes(conversion, node, true, document_boolean(conversion, node, "solid"), properties, mesh);
        mesh->geometry_type = "ElevationGrid";
        mesh->elevation_columns = (uint32_t)columns;
        mesh->elevation_count = (uint32_t)count;
        mesh->elevation_dx = spacing_x;
        mesh->elevation_dz = spacing_z;
    }
    for (unsigned kind = X3D_NORMAL; kind < X3D_PROPERTY_COUNT; ++kind) {
        free(properties[kind].data);
    }
    for (uint32_t set = 0; set < set_count; ++set) free((void *)sets[set].attribute.data);
    free(sets);
    sulfur_primitive_mesh_destroy(primitive);
    return status;
}

static const char *extrusion_diagnostic(const sulfur_extrusion_result *result, char *reason, size_t size)
{
    static const char *const fields[] = {
        [SULFUR_EXTRUSION_CROSS_SECTION] = "crossSection", [SULFUR_EXTRUSION_SPINE] = "spine",
        [SULFUR_EXTRUSION_SCALE] = "scale", [SULFUR_EXTRUSION_ORIENTATION] = "orientation",
        [SULFUR_EXTRUSION_FRAME] = "spine", [SULFUR_EXTRUSION_SIDE] = "crossSection",
        [SULFUR_EXTRUSION_BEGIN_CAP] = "crossSection", [SULFUR_EXTRUSION_END_CAP] = "crossSection",
    };
    static const char *const descriptions[] = {
        [SULFUR_EXTRUSION_ARGUMENT] = "Invalid extrusion configuration",
        [SULFUR_EXTRUSION_CROSS_SECTION] = "Invalid or insufficient cross-section coordinates",
        [SULFUR_EXTRUSION_SPINE] = "Invalid spine coordinates or fewer than two distinct positions",
        [SULFUR_EXTRUSION_SCALE] = "Scale must be finite and positive with one value or one per spine point",
        [SULFUR_EXTRUSION_ORIENTATION] = "Orientation requires a finite axis and angle with one value or one per spine point",
        [SULFUR_EXTRUSION_FRAME] = "Cannot construct a finite spine-aligned frame",
        [SULFUR_EXTRUSION_SIDE] = "Side cell triangulation failed",
        [SULFUR_EXTRUSION_BEGIN_CAP] = "Beginning cap triangulation failed",
        [SULFUR_EXTRUSION_END_CAP] = "Ending cap triangulation failed",
        [SULFUR_EXTRUSION_NORMALS] = "Normal generation failed",
        [SULFUR_EXTRUSION_PRECISION] = "Geometry exceeds representable coordinate precision",
        [SULFUR_EXTRUSION_LIMIT] = "Extrusion exceeds its geometry limits",
        [SULFUR_EXTRUSION_ALLOCATION] = "Extrusion allocation failed",
        [SULFUR_EXTRUSION_CANCELLED] = "Extrusion generation cancelled",
    };
    const char *message = descriptions[result->failure];
    size_t used = (size_t)snprintf(reason, size, "%s", message != NULL ? message : "Extrusion generation failed");
    if (result->spine_point != UINT32_MAX && used < size)
        used += (size_t)snprintf(reason + used, size - used, " at spine point %u", result->spine_point + 1U);
    if (result->profile_corner != UINT32_MAX && used < size)
        used += (size_t)snprintf(reason + used, size - used, ", cross-section corner %u", result->profile_corner + 1U);
    if (result->polygon_failure != SULFUR_POLYGON_VALID && used < size)
        snprintf(reason + used, size - used, " (%s)", sulfur_polygon_failure_string(result->polygon_failure));
    return result->failure < sizeof(fields) / sizeof(*fields) ? fields[result->failure] : NULL;
}

static const char *extrusion_split_message(unsigned mask)
{
    return mask == 3 ? "Both caps triangulated as two outlines meeting at one authored point" :
        mask == 1 ? "Beginning cap triangulated as two outlines meeting at one authored point" :
        "Ending cap triangulated as two outlines meeting at one authored point";
}

static bool extrusion_deadline(void *user)
{
    return asset_deadline_status(user) != SULFUR_STATUS_SUCCESS;
}

static sulfur_status extrusion_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    struct x3d_mesh *mesh)
{
    inspect_fields(conversion, node, "beginCap endCap ccw convex creaseAngle crossSection spine scale orientation solid");
    inspect_children(conversion, node);
    const sulfur_x3d_document *document = conversion->document;
    const sulfur_x3d_field *profile = sulfur_x3d_find_field(document, node->id, "crossSection");
    const sulfur_x3d_field *spine = sulfur_x3d_find_field(document, node->id, "spine");
    const sulfur_x3d_field *scale = sulfur_x3d_find_field(document, node->id, "scale");
    const sulfur_x3d_field *rotation = sulfur_x3d_find_field(document, node->id, "orientation");
    static const sulfur_vec2d default_profile[] = {{1,1},{1,-1},{-1,-1},{-1,1},{1,1}};
    static const sulfur_vec3d default_spine[] = {{0,0,0},{0,1,0}};
    const size_t profile_count = profile != NULL ? profile->count : 5;
    const size_t spine_count = spine != NULL ? spine->count : 2;
    const size_t scale_count = scale != NULL ? scale->count : 0;
    const size_t rotation_count = rotation != NULL ? rotation->count : 0;
    if ((scale_count > 1 && scale_count < spine_count) || (rotation_count > 1 && rotation_count < spine_count)) {
        return invalid_field(conversion, node, scale_count > 1 && scale_count < spine_count ? "scale" : "orientation",
            "Extrusion requires a single value or at least one value for every spine point");
    }
    const double crease = document_number(conversion, node, "creaseAngle", 0) * conversion->angle_unit;
    if (!isfinite(crease) || crease < 0) {
        return invalid_field(conversion, node, "creaseAngle", "Crease angle must be finite and nonnegative");
    }
    if (profile_count > 4096 || spine_count > X3D_GEOMETRY_ITEMS ||
        scale_count > X3D_GEOMETRY_ITEMS || rotation_count > X3D_GEOMETRY_ITEMS ||
        (profile_count > 1 && spine_count > 1 &&
            (uint64_t)(profile_count - 1) * (spine_count - 1) > X3D_GEOMETRY_ITEMS / 6U)) {
        return geometry_limit(conversion, node, "spine", "Extrusion exceeds the geometry item limit");
    }
    const size_t available = conversion->composition->config->composition.max_geometry_bytes -
        conversion->composition->geometry_bytes - conversion->model->geometry_bytes;
    const uint64_t field_bytes = sizeof(*mesh) + sizeof(struct x3d_extrusion) +
        profile_count * sizeof(sulfur_vec2d) + spine_count * sizeof(sulfur_vec3d) +
        scale_count * sizeof(sulfur_vec2d) + rotation_count * sizeof(sulfur_vec4d);
    if (available <= field_bytes) {
        return geometry_limit(conversion, node, NULL, "Extrusion exceeds the composition geometry limit");
    }
    sulfur_vec2d *profile_values = profile != NULL && profile_count != 0 ? calloc(profile_count, sizeof(*profile_values)) : NULL;
    sulfur_vec3d *spine_values = spine != NULL && spine_count != 0 ? calloc(spine_count, sizeof(*spine_values)) : NULL;
    sulfur_vec2d *scales = scale_count != 0 ? calloc(scale_count, sizeof(*scales)) : NULL;
    sulfur_vec4d *orientations = rotation_count != 0 ? calloc(rotation_count, sizeof(*orientations)) : NULL;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if ((profile != NULL && profile_count != 0 && profile_values == NULL) || (spine != NULL && spine_count != 0 && spine_values == NULL) ||
        (scale_count != 0 && scales == NULL) || (rotation_count != 0 && orientations == NULL)) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
        goto cleanup;
    }
    for (size_t i = 0; profile != NULL && i < profile_count; ++i) {
        profile_values[i] = (sulfur_vec2d){profile->value.numbers[i * 2], profile->value.numbers[i * 2 + 1]};
    }
    for (size_t i = 0; spine != NULL && i < spine_count; ++i) {
        spine_values[i] = coordinate_value(spine->value.numbers + i * 3);
    }
    for (size_t i = 0; i < scale_count; ++i) {
        scales[i] = (sulfur_vec2d){scale->value.numbers[i * 2], scale->value.numbers[i * 2 + 1]};
    }
    for (size_t i = 0; i < rotation_count; ++i) {
        const double *r = rotation->value.numbers + i * 4;
        const double angle = r[3] * conversion->angle_unit;
        orientations[i] = (sulfur_vec4d){r[0],r[1],r[2],angle};
    }

    const sulfur_vec2d *points = profile != NULL ? profile_values : default_profile;
    const sulfur_vec3d *path = spine != NULL ? spine_values : default_spine;
    const bool closed_profile = profile_count > 1 && points[0].x == points[profile_count - 1].x &&
        points[0].y == points[profile_count - 1].y;
    const bool closed_spine = spine_count > 1 && path[0].x == path[spine_count - 1].x &&
        path[0].y == path[spine_count - 1].y && path[0].z == path[spine_count - 1].z;
    if (spine_count != 0 && fmax(fabs(path[0].x), fmax(fabs(path[0].y), fabs(path[0].z))) > 65536) {
        mesh->origin = path[0];
        mesh->rebased = true;
    }
    const sulfur_primitive_extrusion_desc extrusion = {.cross_section = points, .spine = path, .scales = scales,
        .orientations = orientations, .cross_section_count = (uint32_t)profile_count, .spine_count = (uint32_t)spine_count,
        .scale_count = (uint32_t)scale_count, .orientation_count = (uint32_t)rotation_count,
        .origin = mesh->origin, .crease_radians = fmin(crease, SULFUR_MATH_PI_F64),
        .max_indices = X3D_GEOMETRY_ITEMS, .max_retained_bytes = available - field_bytes,
        .closed_profile = closed_profile, .closed_spine = closed_spine,
        .begin_cap = document_boolean(conversion, node, "beginCap"),
        .end_cap = document_boolean(conversion, node, "endCap"),
        .reverse_winding = !document_boolean(conversion, node, "ccw"), .retain_sources = true};
    mesh->geometry_type = "Extrusion";
    mesh->solid = document_boolean(conversion, node, "solid");
    const sulfur_extrusion_options options = {
        .split_touching_caps = conversion->composition->config->recover_malformed_assets,
        .cancelled = conversion_cancelled, .cancel_user = conversion->composition};
    sulfur_extrusion_result result;
    status = sulfur_primitive_extrusion_ex(&extrusion, NULL, &options, &mesh->primitive, &result);
    if (status == SULFUR_STATUS_SUCCESS) {
        mesh->extrusion = malloc(sizeof(*mesh->extrusion));
        if (mesh->extrusion == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        } else {
            *mesh->extrusion = (struct x3d_extrusion){.desc = extrusion,
                .fields = {profile_values,spine_values,scales,orientations}};
            if (result.split_caps != 0) {
                sulfur_x3d_document_diagnostic diagnostic;
                conversion_diagnostic(&diagnostic, SULFUR_X3D_DIAGNOSTIC_FIELD, node, "crossSection",
                    extrusion_split_message(result.split_caps));
                diagnostic_source_at(&diagnostic, document, node);
                diagnostic.recovered = true;
                record_diagnostic(conversion->model, &diagnostic);
            }
            return status;
        }
    }
    if (result.failure != SULFUR_EXTRUSION_VALID) {
        char reason[192];
        const char *field = extrusion_diagnostic(&result, reason, sizeof(reason));
        const bool resource = result.failure == SULFUR_EXTRUSION_LIMIT ||
            result.failure == SULFUR_EXTRUSION_ALLOCATION || result.failure == SULFUR_EXTRUSION_CANCELLED ||
            result.polygon_failure == SULFUR_POLYGON_WORK_LIMIT;
        conversion_diagnostic(conversion->diagnostic, resource ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
            SULFUR_X3D_DIAGNOSTIC_FIELD, node, field, reason);
        diagnostic_source_at(conversion->diagnostic, document, node);
    }
cleanup:
    free(orientations);
    free(scales);
    free(spine_values);
    free(profile_values);
    return status;
}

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

static void x3d_nurbs_destroy(struct x3d_nurbs *nurbs)
{
    free(nurbs->knots[1]);
    free(nurbs->knots[0]);
    free(nurbs->weights);
    free(nurbs->points);
}

static void destroy_nurbs_geometry(struct x3d_nurbs_geometry *geometry)
{
    if (geometry == NULL) return;
    x3d_nurbs_destroy(&geometry->control);
    x3d_nurbs_destroy(&geometry->texture);
    free(geometry);
}

static size_t nurbs_retained_bytes(const struct x3d_nurbs *nurbs)
{
    const sulfur_nurbs_surface *surface = &nurbs->surface;
    const size_t points = (size_t)surface->u.count * (surface->v.count != 0 ? surface->v.count : 1);
    return (nurbs->points != NULL ? points*sizeof(*nurbs->points) : 0) +
        (nurbs->weights != NULL ? points*sizeof(*nurbs->weights) : 0) +
        (nurbs->knots[0] != NULL ? surface->u.knot_count*sizeof(*nurbs->knots[0]) : 0) +
        (nurbs->knots[1] != NULL ? surface->v.knot_count*sizeof(*nurbs->knots[1]) : 0);
}

static int32_t nurbs_integer(const struct conversion *conversion, const sulfur_x3d_node *node, const char *name, int32_t fallback)
{
    const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document, node->id, name);
    return field != NULL ? field->value.integers[0] : fallback;
}

static bool nurbs_cancelled(void *user)
{
    return composition_status(user) != SULFUR_STATUS_SUCCESS;
}

static sulfur_nurbs_tessellation x3d_nurbs_options(struct conversion *conversion, sulfur_vec3d origin, const struct x3d_nurbs *nurbs)
{
    return (sulfur_nurbs_tessellation){.origin = origin, .u_subdivisions = nurbs->subdivisions[0],
        .v_subdivisions = nurbs->subdivisions[1], .limits = {.max_indices = X3D_GEOMETRY_ITEMS,
        .max_retained_bytes = generated_geometry_budget(conversion) - sizeof(struct x3d_mesh),
        .cancelled = nurbs_cancelled, .user = conversion->composition}};
}

static sulfur_status nurbs_child(struct conversion *conversion, const sulfur_x3d_node *child, const char *field,
    const sulfur_x3d_node **target)
{
    const bool implicit_coord = strcmp(field, "controlPoint") == 0 && child->container_field != NULL &&
        strcmp(child->container_field, "coord") == 0 &&
        sulfur_x3d_find_field(conversion->document, child->id, "containerField") == NULL;
    const sulfur_x3d_node *resolved = resolved_node(conversion, child, implicit_coord ? "coord" : field, true);
    if (resolved == NULL) return SULFUR_STATUS_SUCCESS;
    if (*target != NULL) return invalid_field(conversion, child, "containerField", "Duplicate NURBS property");
    *target = resolved;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status x3d_nurbs_load(struct conversion *conversion, const sulfur_x3d_node *node,
    const sulfur_x3d_field *points, bool surface, bool texture, struct x3d_nurbs *nurbs)
{
    const sulfur_x3d_document *document = conversion->document;
    const char *orders[] = {surface ? "uOrder" : "order", "vOrder"};
    const char *knots[] = {surface ? "uKnot" : "knot", "vKnot"};
    const char *closures[] = {surface ? "uClosed" : "closed", "vClosed"};
    const char *tessellation[] = {surface ? "uTessellation" : "tessellation", "vTessellation"};
    const int32_t u = surface ? nurbs_integer(conversion, node, "uDimension", 0) :
        points != NULL && points->count <= INT32_MAX ? (int32_t)points->count : 0;
    const int32_t v = surface ? nurbs_integer(conversion, node, "vDimension", 0) : 1;
    if (u < 0 || v < 0) return invalid_field(conversion, node, u < 0 ? "uDimension" : "vDimension",
        "NURBS dimensions must be nonnegative");
    const uint64_t count = (uint64_t)u * v;
    if (count > X3D_NURBS_CONTROLS) return geometry_limit(conversion, node, "controlPoint", "Too many NURBS controls");
    if (count == 0 || points == NULL || points->count == 0) return SULFUR_STATUS_SUCCESS;
    if (points->count < count) return invalid_field(conversion, node, "controlPoint", "Incomplete NURBS control grid");
    const sulfur_x3d_field *weight = sulfur_x3d_find_field(document, node->id, "weight");
    const double *weights = weight != NULL && weight->count == count ? weight->value.numbers : NULL;
    for (uint32_t i = 0; weights != NULL && i < count; ++i) {
        if (!(weights[i] > 0 && isfinite(weights[i]))) weights = NULL;
    }
    if (weight != NULL && weight->count != 0 && weights == NULL) {
        conversion_warning(conversion, node, "weight", "Invalid NURBS weights replaced with unit weights",
                SULFUR_X3D_DIAGNOSTIC_FIELD, true);
    }
    const uint32_t dimensions[] = {(uint32_t)u, (uint32_t)v};
    nurbs->authored_dimensions[0] = dimensions[0];
    nurbs->authored_dimensions[1] = dimensions[1];
    bool periodic[2] = {false, false};
    sulfur_nurbs_axis *axes[] = {&nurbs->surface.u, &nurbs->surface.v};
    for (unsigned a = 0; a < (surface ? 2U : 1U); ++a) {
        const int32_t order = nurbs_integer(conversion, node, orders[a], 3);
        if (order < 2) return invalid_field(conversion, node, orders[a], "NURBS order must be at least two");
        if (order > SULFUR_NURBS_MAX_ORDER || dimensions[a] < (uint32_t)order) {
            unsupported(conversion, node, orders[a], "NURBS order exceeds the supported order or control count");
            return SULFUR_STATUS_SUCCESS;
        }
        const int32_t hint = texture ? 1 : nurbs_integer(conversion, node, tessellation[a], 0);
        const uint64_t divisions = hint > 0 ? (uint32_t)hint : (hint == 0 ? 2U : (uint32_t)-(int64_t)hint) * (uint64_t)dimensions[a];
        if (divisions > X3D_NURBS_SUBDIVISIONS) {
            return geometry_limit(conversion, node, tessellation[a], "NURBS tessellation exceeds the subdivision limit");
        }
        nurbs->subdivisions[a] = (uint32_t)divisions;
        const sulfur_x3d_field *field = sulfur_x3d_find_field(document, node->id, knots[a]);
        *axes[a] = (sulfur_nurbs_axis){field != NULL ? field->value.numbers : NULL, dimensions[a], (uint32_t)order,
            field != NULL ? (uint32_t)field->count : 0};
        sulfur_vec2d domain;
        if (sulfur_nurbs_continuous_axis_domain(axes[a],&domain) != SULFUR_STATUS_SUCCESS) {
            if (field != NULL && field->count != 0) {
                conversion_warning(conversion, node, knots[a], "Invalid NURBS knots replaced with a uniform vector",
                    SULFUR_X3D_DIAGNOSTIC_FIELD, true);
            }
            const sulfur_x3d_field *closed = texture ? NULL : sulfur_x3d_find_field(document, node->id, closures[a]);
            periodic[a] = closed != NULL && closed->value.boolean && sulfur_nurbs_grid_has_unit_weight_seam_f64(points->value.numbers,
                weights,dimensions[0],dimensions[1],points->tuple_size,(uint32_t)order,a != 0);
            if (periodic[a]) axes[a]->count += (uint32_t)order - 2;
            axes[a]->knot_count = axes[a]->count + (uint32_t)order;
            nurbs->knots[a] = calloc(axes[a]->knot_count, sizeof(*nurbs->knots[a]));
            if (nurbs->knots[a] == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            const sulfur_status status = sulfur_nurbs_knots_f64(axes[a]->count, axes[a]->order, !periodic[a], nurbs->knots[a]);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        } else {
            nurbs->knots[a] = malloc(axes[a]->knot_count*sizeof(*nurbs->knots[a]));
            if (nurbs->knots[a] == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            memcpy(nurbs->knots[a],axes[a]->knots,axes[a]->knot_count*sizeof(*nurbs->knots[a]));
        }
        axes[a]->knots = nurbs->knots[a];
    }
    const uint32_t columns = axes[0]->count, rows = surface ? axes[1]->count : 1;
    if ((uint64_t)columns * rows > X3D_NURBS_CONTROLS) {
        return geometry_limit(conversion, node, "controlPoint", "Periodic NURBS controls exceed the control limit");
    }
    const uint32_t stored = columns * rows;
    nurbs->points = calloc(stored, sizeof(*nurbs->points));
    nurbs->weights = weights != NULL ? calloc(stored, sizeof(*nurbs->weights)) : NULL;
    if (nurbs->points == NULL || (weights != NULL && nurbs->weights == NULL)) return SULFUR_STATUS_ALLOCATION_FAILED;
    for (uint32_t j = 0; j < rows; ++j) {
        for (uint32_t i = 0; i < columns; ++i) {
            const uint32_t source = (periodic[1] ? j % (v - 1) : j) * u + (periodic[0] ? i % (u - 1) : i);
            const double *p = points->value.numbers + (size_t)source * points->tuple_size;
            const double w = weights != NULL ? weights[source] : 1;
            const sulfur_vec3d position = {p[0] / w, p[1] / w, points->tuple_size == 3 ? p[2] / w : 0};
            if (!isfinite(position.x) || !isfinite(position.y) || !isfinite(position.z)) {
                return geometry_limit(conversion, node, "weight", "NURBS control position exceeds FP64 range");
            }
            nurbs->points[i + j * columns] = position;
            if (weights != NULL) nurbs->weights[i + j * columns] = w;
        }
    }
    nurbs->surface.control_points = nurbs->points;
    nurbs->surface.weights = nurbs->weights;
    nurbs->surface.weight_count = weights != NULL ? stored : 0;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_nurbs_curve x3d_nurbs_curve(const struct x3d_nurbs *nurbs)
{
    return (sulfur_nurbs_curve){nurbs->surface.u, nurbs->surface.control_points, nurbs->surface.weights,
        nurbs->surface.weight_count};
}

enum { X3D_INTERPOLATOR_COUNT = 1024, X3D_INTERPOLATOR_BYTES = 64 << 20 };

struct x3d_interpolator_type {
    const char *name;
    sulfur_x3d_field_type output;
    sulfur_animation_interpolator_mode mode;
    unsigned components;
    bool array, nurbs, surface;
};

static const struct x3d_interpolator_type interpolator_types[] = {
    {"ScalarInterpolator", SULFUR_X3D_SFFLOAT, SULFUR_ANIMATION_INTERPOLATE_LINEAR, .components = 1},
    {"PositionInterpolator", SULFUR_X3D_SFVEC3F, SULFUR_ANIMATION_INTERPOLATE_LINEAR, .components = 3},
    {"PositionInterpolator2D", SULFUR_X3D_SFVEC2F, SULFUR_ANIMATION_INTERPOLATE_LINEAR, .components = 2},
    {"OrientationInterpolator", SULFUR_X3D_SFROTATION, SULFUR_ANIMATION_INTERPOLATE_ROTATION, .components = 4},
    {"ColorInterpolator", SULFUR_X3D_SFCOLOR, SULFUR_ANIMATION_INTERPOLATE_COLOR, .components = 3},
    {"CoordinateInterpolator", SULFUR_X3D_MFVEC3F, SULFUR_ANIMATION_INTERPOLATE_LINEAR, .components = 3, .array = true},
    {"CoordinateInterpolator2D", SULFUR_X3D_MFVEC2F, SULFUR_ANIMATION_INTERPOLATE_LINEAR, .components = 2, .array = true},
    {"NormalInterpolator", SULFUR_X3D_MFVEC3F, SULFUR_ANIMATION_INTERPOLATE_NORMALS, .components = 3, .array = true},
    {"SplineScalarInterpolator", SULFUR_X3D_SFFLOAT, SULFUR_ANIMATION_INTERPOLATE_SPLINE, .components = 1},
    {"SplinePositionInterpolator", SULFUR_X3D_SFVEC3F, SULFUR_ANIMATION_INTERPOLATE_SPLINE, .components = 3},
    {"SplinePositionInterpolator2D", SULFUR_X3D_SFVEC2F, SULFUR_ANIMATION_INTERPOLATE_SPLINE, .components = 2},
    {"SquadOrientationInterpolator", SULFUR_X3D_SFROTATION, SULFUR_ANIMATION_INTERPOLATE_SQUAD, .components = 4},
    {"EaseInEaseOut", SULFUR_X3D_SFFLOAT, SULFUR_ANIMATION_INTERPOLATE_EASE, .components = 2},
    {"NurbsPositionInterpolator", SULFUR_X3D_SFVEC3F, SULFUR_ANIMATION_INTERPOLATE_LINEAR, .components = 3, .nurbs = true},
    {"NurbsOrientationInterpolator", SULFUR_X3D_SFROTATION, SULFUR_ANIMATION_INTERPOLATE_ROTATION, .components = 4, .nurbs = true},
    {"NurbsSurfaceInterpolator", SULFUR_X3D_SFVEC3F, SULFUR_ANIMATION_INTERPOLATE_LINEAR, .components = 3, .nurbs = true, .surface = true},
};

struct x3d_interpolator {
    sulfur_x3d_interpolator_info info;
    const struct x3d_interpolator_type *type;
    sulfur_animation_interpolator *keys;
    sulfur_x3d_interpolator_values authored;
    double *authored_values;
    struct x3d_nurbs nurbs;
    double angle_unit;
    uint32_t index;
};

static const struct x3d_interpolator_type *x3d_interpolator_type(const char *name)
{
    for (size_t i = 0; i < sizeof(interpolator_types)/sizeof(interpolator_types[0]); ++i) {
        if (strcmp(interpolator_types[i].name, name) == 0) {
            return &interpolator_types[i];
        }
    }
    return NULL;
}

static void x3d_interpolator_destroy(struct x3d_interpolator *interpolator)
{
    if (interpolator != NULL) {
        free((void *)interpolator->info.def);
        sulfur_animation_interpolator_destroy(interpolator->keys);
        free(interpolator->authored_values);
        x3d_nurbs_destroy(&interpolator->nurbs);
        free(interpolator);
    }
}

static uint64_t x3d_key_bytes(const struct x3d_interpolator_type *type, const sulfur_x3d_interpolator_values *values)
{
    const uint64_t outputs = values->key_count != 0 ? values->value_count / values->key_count : 0;
    return sizeof(double) * ((uint64_t)values->key_count + (uint64_t)type->components *
        ((uint64_t)values->value_count + values->velocity_count)) + sizeof(float)*type->components*outputs;
}

static sulfur_status x3d_interpolator_keys(const struct x3d_interpolator *interpolator,
    const sulfur_x3d_interpolator_values *values, sulfur_animation_interpolator **sampler)
{
    const struct x3d_interpolator_type *type = interpolator->type;
    if ((!type->array && values->key_count != values->value_count) ||
        (values->key_count != 0 && values->keys == NULL) ||
        (values->value_count != 0 && values->values == NULL) ||
        (values->velocity_count != 0 && values->velocities == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (values->key_count > 65536 || x3d_key_bytes(type, values) > X3D_INTERPOLATOR_BYTES) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    for (uint32_t i = 0; i < values->key_count; ++i) {
        if (fabs(values->keys[i]) > FLT_MAX) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    const double *keys = values->values;
    double *rotations = NULL;
    if (type->output == SULFUR_X3D_SFROTATION && values->value_count != 0) {
        rotations = malloc((size_t)values->value_count * 4 * sizeof(*rotations));
        if (rotations == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        for (uint32_t i = 0; i < values->value_count; ++i) {
            const double *r = values->values+4*i;
            const double radians = r[3]*interpolator->angle_unit;
            sulfur_quatd q = {0,0,0,1};
            if (!isfinite(r[0]) || !isfinite(r[1]) || !isfinite(r[2]) || !isfinite(radians) ||
                (radians != 0 && sulfur_quatd_from_axis_angle((sulfur_vec3d){r[0],r[1],r[2]}, radians, &q) != SULFUR_STATUS_SUCCESS)) {
                free(rotations);
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            memcpy(rotations+4*i,(double[]){q.x,q.y,q.z,q.w},4*sizeof(double));
        }
        keys = rotations;
    }
    const sulfur_animation_interpolator_desc description = {
        .mode = type->mode, .keys = values->keys, .values = keys, .velocities = values->velocities,
        .key_count = values->key_count, .value_count = values->value_count, .velocity_count = values->velocity_count,
        .components = type->components, .closed = values->closed, .normalize_velocity = values->normalize_velocity,
    };
    const sulfur_status status = sulfur_animation_interpolator_create(&description, sampler);
    free(rotations);
    return status;
}

static sulfur_status x3d_load_interpolator(struct conversion *conversion, const sulfur_x3d_node *node,
    const struct x3d_interpolator_type *type)
{
    sulfur_x3d *model = conversion->model;
    const sulfur_x3d_document *document = conversion->document;
    if (model->interpolator_count + conversion->composition->interpolator_count >= X3D_INTERPOLATOR_COUNT) {
        return geometry_limit(conversion, node, NULL, "Composed interpolator count limit exceeded");
    }
    const bool easing = type->mode == SULFUR_ANIMATION_INTERPOLATE_EASE;
    struct x3d_interpolator *interpolator = calloc(1, sizeof(*interpolator));
    if (interpolator == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    model->bindings[node->id].interpolator = interpolator;
    interpolator->type = type;
    interpolator->angle_unit = conversion->angle_unit;
    interpolator->info = (sulfur_x3d_interpolator_info){.node_type = type->name, .source_node = node->id,
        .input_field = "set_fraction", .input_type = type->surface ? SULFUR_X3D_SFVEC2F : SULFUR_X3D_SFFLOAT,
        .output_field = type->surface ? "position_changed" : easing ? "modifiedFraction_changed" : "value_changed",
        .output_type = type->output, .normal_field = type->surface ? "normal_changed" : NULL,
        .normal_type = type->surface ? SULFUR_X3D_SFVEC3F : SULFUR_X3D_RAW,
        .upper = {1,1}};
    if (node->def != NULL) {
        interpolator->info.def = strdup(node->def);
        if (interpolator->info.def == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    uint64_t bytes = sizeof(*interpolator);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (type->nurbs) {
        const sulfur_x3d_node *control = NULL;
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document, node->first_child);
             child != NULL && status == SULFUR_STATUS_SUCCESS; child = sulfur_x3d_get_node(document, child->next_sibling)) {
            if (strcmp(child->type,"Coordinate") == 0 || strcmp(child->type,"CoordinateDouble") == 0) {
                status = nurbs_child(conversion, child, "controlPoint", &control);
            } else if (strncmp(child->type,"Metadata",8) != 0) {
                unsupported(conversion, child, NULL, "Unsupported NURBS interpolator child");
            }
        }
        const sulfur_x3d_field *points = control != NULL ? sulfur_x3d_find_field(document, control->id, "point") : NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = x3d_nurbs_load(conversion, node, points, type->surface, true, &interpolator->nurbs);
        }
        struct x3d_nurbs *nurbs = &interpolator->nurbs;
        if (status == SULFUR_STATUS_SUCCESS && nurbs->points != NULL) {
            sulfur_nurbs_axis *axes[] = {&nurbs->surface.u, &nurbs->surface.v};
            bytes += (size_t)axes[0]->count*(type->surface ? axes[1]->count : 1U) * sizeof(sulfur_vec3d) +
                nurbs->surface.weight_count*sizeof(double);
            for (unsigned i = 0; i < (type->surface ? 2U : 1U); ++i) {
                sulfur_nurbs_axis *axis = axes[i];
                bytes += (size_t)axis->knot_count*sizeof(double);
                if (nurbs->knots[i] == NULL) {
                    nurbs->knots[i] = malloc(axis->knot_count*sizeof(double));
                    if (nurbs->knots[i] == NULL) {
                        return SULFUR_STATUS_ALLOCATION_FAILED;
                    }
                    memcpy(nurbs->knots[i], axis->knots, axis->knot_count*sizeof(double));
                    axis->knots = nurbs->knots[i];
                }
                sulfur_vec2d domain;
                if (sulfur_nurbs_axis_domain(axis, &domain) != SULFUR_STATUS_SUCCESS) {
                    return invalid_field(conversion, node, "knot", "Invalid NURBS interpolator domain");
                }
                if (i == 0) {
                    interpolator->info.lower.x = domain.x;
                    interpolator->info.upper.x = domain.y;
                } else {
                    interpolator->info.lower.y = domain.x;
                    interpolator->info.upper.y = domain.y;
                }
            }
        }
    } else {
        const sulfur_x3d_field *key = sulfur_x3d_find_field(document, node->id, "key");
        const sulfur_x3d_field *value = sulfur_x3d_find_field(document, node->id, easing ? "easeInEaseOut" : "keyValue");
        const sulfur_x3d_field *velocity = sulfur_x3d_find_field(document, node->id, "keyVelocity");
        const sulfur_x3d_field *closed = sulfur_x3d_find_field(document, node->id, "closed");
        const sulfur_x3d_field *normalize = sulfur_x3d_find_field(document, node->id, "normalizeVelocity");
        const sulfur_x3d_interpolator_values fields = {
            .keys = key != NULL ? key->value.numbers : NULL, .key_count = key != NULL ? key->count : 0,
            .values = value != NULL ? value->value.numbers : NULL, .value_count = value != NULL ? value->count : 0,
            .velocities = velocity != NULL ? velocity->value.numbers : NULL, .velocity_count = velocity != NULL ? velocity->count : 0,
            .closed = closed != NULL && closed->value.boolean, .normalize_velocity = normalize != NULL && normalize->value.boolean};
        const size_t key_components = fields.key_count;
        const size_t value_components = (size_t)fields.value_count*type->components;
        const size_t velocity_components = (size_t)fields.velocity_count*type->components;
        const size_t components = key_components + value_components + velocity_components;
        bytes += x3d_key_bytes(type, &fields) + components*sizeof(double);
        if (bytes <= X3D_INTERPOLATOR_BYTES - conversion->composition->interpolator_bytes - model->interpolator_bytes) {
            status = x3d_interpolator_keys(interpolator, &fields, &interpolator->keys);
            if (status == SULFUR_STATUS_SUCCESS && components != 0) {
                double *retained = malloc(components*sizeof(*retained));
                if (retained == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
                interpolator->authored_values = retained;
                interpolator->authored = fields;
                if (key_components != 0) memcpy(retained,fields.keys,key_components*sizeof(*retained));
                if (value_components != 0) memcpy(retained+key_components,fields.values,value_components*sizeof(*retained));
                if (velocity_components != 0)
                    memcpy(retained+key_components+value_components,fields.velocities,velocity_components*sizeof(*retained));
                interpolator->authored.keys = key_components != 0 ? retained : NULL;
                interpolator->authored.values = value_components != 0 ? retained+key_components : NULL;
                interpolator->authored.velocities = velocity_components != 0 ? retained+key_components+value_components : NULL;
            }
        }
        if (status == SULFUR_STATUS_INVALID_ARGUMENT) {
            return invalid_field(conversion, node, "keyValue", "Invalid interpolator keys or values");
        }
        if (fields.key_count != 0) {
            interpolator->info.key_count = fields.key_count;
            interpolator->info.lower.x = fields.keys[0];
            interpolator->info.upper.x = fields.keys[fields.key_count-1];
        }
    }
    if (status == SULFUR_STATUS_INVALID_RANGE ||
        bytes > X3D_INTERPOLATOR_BYTES - conversion->composition->interpolator_bytes - model->interpolator_bytes) {
        return geometry_limit(conversion, node, NULL, "Interpolator data exceeds the composition limit");
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        ++model->interpolator_count;
        model->interpolator_bytes += bytes;
        inspect_fields(conversion, node, type->nurbs ? "knot order weight uDimension vDimension uOrder vOrder uKnot vKnot" :
            "key keyValue keyVelocity closed normalizeVelocity easeInEaseOut");
    }
    return status;
}

static sulfur_status prepare_interpolators(struct conversion *conversion, uint32_t count)
{
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_x3d_node *node = sulfur_x3d_get_node(conversion->document, i);
        const struct x3d_interpolator_type *type = node->use == NULL ? x3d_interpolator_type(node->type) : NULL;
        if (type == NULL) {
            continue;
        }
        const sulfur_x3d_node *parent = sulfur_x3d_get_node(conversion->document, node->parent);
        while (parent != NULL && strcmp(parent->type, "ProtoDeclare") != 0 &&
            strcmp(parent->type, "ExternProtoDeclare") != 0 && strcmp(parent->type, "Script") != 0) {
            parent = sulfur_x3d_get_node(conversion->document, parent->parent);
        }
        if (parent == NULL) {
            sulfur_x3d_document_diagnostic ignored = {0};
            sulfur_x3d_document_diagnostic *diagnostic = conversion->diagnostic;
            const bool skip = conversion->composition->config->skip_invalid_interpolators;
            if (skip) conversion->diagnostic = &ignored;
            const sulfur_status status = x3d_load_interpolator(conversion, node, type);
            conversion->diagnostic = diagnostic;
            if (skip && status == SULFUR_STATUS_INVALID_ARGUMENT) {
                struct x3d_binding *binding = &conversion->model->bindings[i];
                x3d_interpolator_destroy(binding->interpolator);
                binding->interpolator = NULL;
                conversion_warning(conversion,node,ignored.field, "Skipped interpolator with invalid keys or values",
                SULFUR_X3D_DIAGNOSTIC_FIELD, false);
                continue;
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                if (skip && diagnostic != NULL) *diagnostic = ignored;
                return status;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status publish_interpolators(struct composition *composition)
{
    sulfur_x3d *model = composition->root;
    if (composition->interpolator_count == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    model->interpolators = calloc(composition->interpolator_count, sizeof(*model->interpolators));
    if (model->interpolators == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    model->authored_interpolator_count = model->interpolator_count = composition->interpolator_count;
    uint32_t index = 0;
    for (sulfur_x3d *source = model; source != NULL; source = source->next_document) {
        for (uint32_t i = 0; i < source->binding_count; ++i) {
            struct x3d_interpolator *interpolator = source->bindings[i].interpolator;
            if (interpolator != NULL) {
                interpolator->index = index;
                interpolator->info.document = source->document_index;
                model->interpolators[index++] = interpolator;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool nurbs_renderable(const char *name)
{
    return strcmp(name,"NurbsCurve") == 0 || strcmp(name,"NurbsPatchSurface") == 0 ||
        strcmp(name,"NurbsTrimmedSurface") == 0 || strcmp(name,"NurbsSweptSurface") == 0 ||
        strcmp(name,"NurbsSwungSurface") == 0;
}

struct nurbs_polyline {
    sulfur_vec3d *points;
    uint32_t count;
};

static sulfur_status nurbs_curve_points(struct conversion *conversion, const sulfur_x3d_node *node, struct nurbs_polyline *line)
{
    const sulfur_x3d_document *document = conversion->document;
    const bool polyline = strcmp(node->type,"ContourPolyline2D") == 0;
    const bool planar = polyline || strcmp(node->type,"NurbsCurve2D") == 0;
    const sulfur_x3d_node *source = node;
    if (!planar) {
        source = NULL;
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document,node->first_child);
            child != NULL && status == SULFUR_STATUS_SUCCESS; child = sulfur_x3d_get_node(document,child->next_sibling)) {
            if (strcmp(child->type,"Coordinate") == 0 || strcmp(child->type,"CoordinateDouble") == 0) {
                status = nurbs_child(conversion,child,"controlPoint",&source);
            } else {
                unsupported(conversion,child,NULL,"Unsupported NURBS curve property");
            }
        }
        if (status != SULFUR_STATUS_SUCCESS || source == NULL) return status;
    }
    inspect_fields(conversion,node,polyline ? "controlPoint point" :
        planar ? "controlPoint weight knot order closed tessellation" : "weight knot order closed tessellation");
    if (planar) inspect_children(conversion,node);
    else {
        inspect_fields(conversion,source,"point");
        inspect_children(conversion,source);
    }
    const sulfur_x3d_field *points = sulfur_x3d_find_field(document,source->id,planar ? "controlPoint" : "point");
    if (polyline) {
        if (points == NULL) points = sulfur_x3d_find_field(document,source->id,"point");
        if (points == NULL || points->count == 0) return SULFUR_STATUS_SUCCESS;
        if (points->count > 4096) return geometry_limit(conversion,node,"controlPoint","Too many contour points");
        line->points = calloc(points->count,sizeof(*line->points));
        if (line->points == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        for (size_t i = 0; i < points->count; ++i) {
            const sulfur_vec3d p = {points->value.numbers[2*i],points->value.numbers[2*i+1],0};
            if (line->count == 0 || !sulfur_polyline_points_match_f64(p,line->points[line->count-1],1e-12)) line->points[line->count++] = p;
        }
        return SULFUR_STATUS_SUCCESS;
    }

    struct x3d_nurbs input = {0};
    sulfur_status status = x3d_nurbs_load(conversion,node,points,false,false,&input);
    if (status == SULFUR_STATUS_SUCCESS && input.points != NULL) {
        const sulfur_nurbs_curve curve = x3d_nurbs_curve(&input);
        const sulfur_nurbs_limits limits = {.max_samples = 4096, .cancelled = nurbs_cancelled, .user = conversion->composition};
        status = sulfur_nurbs_curve_polyline_f64(&curve,input.subdivisions[0],1e-12,&limits,&line->points,&line->count);
        if (status == SULFUR_STATUS_UNSUPPORTED) status = invalid_field(conversion,node,"knot","Disconnected NURBS segments");
    }
    x3d_nurbs_destroy(&input);
    return status;
}

static sulfur_status nurbs_read_contour(struct conversion *conversion, const sulfur_x3d_node *node, sulfur_contour_f64 *contour)
{
    inspect_fields(conversion,node,"");
    const sulfur_x3d_document *document = conversion->document;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (const sulfur_x3d_node *source = sulfur_x3d_get_node(document,node->first_child);
        source != NULL && status == SULFUR_STATUS_SUCCESS; source = sulfur_x3d_get_node(document,source->next_sibling)) {
        if (strcmp(source->type,"ContourPolyline2D") != 0 && strcmp(source->type,"NurbsCurve2D") != 0) {
            unsupported(conversion,source,NULL,"Unsupported contour segment");
            continue;
        }
        const sulfur_x3d_node *curve = resolved_node(conversion,source,"children",true);
        if (curve == NULL) continue;
        struct nurbs_polyline line = {0};
        status = nurbs_curve_points(conversion,curve,&line);
        if (status == SULFUR_STATUS_SUCCESS && line.count < 2) {
            status = invalid_field(conversion,curve,"controlPoint","Empty contour segment");
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_contour_append_planar_f64(contour,line.points,line.count,1025,1e-12);
            if (status == SULFUR_STATUS_INVALID_ARGUMENT)
                status = invalid_field(conversion,curve,"controlPoint","Contour segments must meet");
            if (status == SULFUR_STATUS_INVALID_RANGE)
                status = geometry_limit(conversion,curve,"controlPoint","Contour exceeds sample limit");
        }
        free(line.points);
    }
    if (status == SULFUR_STATUS_SUCCESS && !sulfur_contour_close_f64(contour,1e-12)) {
        status = invalid_field(conversion,node,"children","Contour must form a closed loop");
    }
    return status;
}

static sulfur_status nurbs_trimmed_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    const sulfur_nurbs_surface *surface, const sulfur_nurbs_tessellation *settings, sulfur_primitive_mesh **mesh)
{
    const sulfur_x3d_document *document = conversion->document;
    sulfur_contour_f64 contours[64] = {0};
    size_t count = 0;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document,node->first_child);
        child != NULL && status == SULFUR_STATUS_SUCCESS; child = sulfur_x3d_get_node(document,child->next_sibling)) {
        if (strcmp(child->type,"Contour2D") != 0) continue;
        const sulfur_x3d_node *contour = resolved_node(conversion,child,"trimmingContour",true);
        if (contour == NULL) continue;
        if (count == sizeof(contours)/sizeof(*contours)) {
            status = geometry_limit(conversion,node,"trimmingContour","Too many trimming contours");
        } else {
            status = nurbs_read_contour(conversion,contour,&contours[count++]);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_nurbs_trimmed_surface_tessellate(surface,settings,contours,count,mesh);
        if (status == SULFUR_STATUS_INVALID_ARGUMENT) {
            status = invalid_field(conversion,node,"trimmingContour","Invalid domain, intersections, nesting or contour winding");
        }
    }
    for (size_t i = 0; i < count; ++i) free(contours[i].points);
    return status;
}

static sulfur_status nurbs_sweep_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    bool swung, struct x3d_mesh *mesh)
{
    inspect_fields(conversion,node,"ccw solid");
    const sulfur_x3d_document *document = conversion->document;
    const sulfur_x3d_node *profile = NULL, *trajectory = NULL;
    const char *profile_field = swung ? "profileCurve" : "crossSectionCurve";
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document,node->first_child);
        child != NULL && status == SULFUR_STATUS_SUCCESS; child = sulfur_x3d_get_node(document,child->next_sibling)) {
        const bool named = sulfur_x3d_find_field(document,child->id,"containerField") != NULL;
        const bool planar = strcmp(child->type,"NurbsCurve2D") == 0 || strcmp(child->type,"ContourPolyline2D") == 0;
        const bool path = planar ? swung && (named ? strcmp(child->container_field,"trajectoryCurve") == 0 : profile != NULL) :
            !swung && strcmp(child->type,"NurbsCurve") == 0;
        if (planar || path) {
            const char *field = named ? (path ? "trajectoryCurve" : profile_field) :
                (planar ? "children" : "geometry");
            status = nurbs_child(conversion,child,field,path ? &trajectory : &profile);
        } else {
            unsupported(conversion,child,NULL,"Unsupported NURBS sweep property");
        }
    }
    if (status != SULFUR_STATUS_SUCCESS || profile == NULL || trajectory == NULL) return status;
    if (generated_geometry_budget(conversion) <= sizeof(*mesh)) {
        return geometry_limit(conversion,node,NULL,"NURBS sweep exceeds the composition limit");
    }
    struct nurbs_polyline section = {0}, spine = {0};
    status = nurbs_curve_points(conversion,profile,&section);
    if (status == SULFUR_STATUS_SUCCESS) status = nurbs_curve_points(conversion,trajectory,&spine);
    sulfur_vec2d *points = NULL;
    if (status == SULFUR_STATUS_SUCCESS && section.count >= 2 && spine.count >= 2) {
        points = calloc(section.count,sizeof(*points));
        if (points == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
        else {
            for (uint32_t i = 0; i < section.count; ++i) {
                const sulfur_vec3d p = section.points[i];
                points[i] = swung ? (sulfur_vec2d){p.y,p.x} : (sulfur_vec2d){-p.x,p.y};
            }
            if (swung) {
                for (uint32_t i = 0; i < spine.count; ++i) {
                    spine.points[i] = (sulfur_vec3d){spine.points[i].x,0,spine.points[i].y};
                }
            }
            const bool closed_section = sulfur_polyline_points_match_f64(section.points[0],section.points[section.count-1],1e-12);
            const bool closed_spine = sulfur_polyline_points_match_f64(spine.points[0],spine.points[spine.count-1],1e-12);
            if (closed_section) points[section.count-1] = points[0];
            if (closed_spine) spine.points[spine.count-1] = spine.points[0];
            const sulfur_vec3d first = spine.points[0];
            if (fmax(fabs(first.x),fmax(fabs(first.y),fabs(first.z))) > 65536) {
                mesh->origin = first;
                mesh->rebased = true;
            }
            const sulfur_primitive_extrusion_desc desc = {.cross_section = points, .cross_section_count = section.count,
                .spine = spine.points, .spine_count = spine.count, .closed_profile = closed_section, .closed_spine = closed_spine,
                .origin = mesh->origin, .crease_radians = SULFUR_MATH_PI_F64, .max_indices = X3D_GEOMETRY_ITEMS,
                .max_retained_bytes = generated_geometry_budget(conversion)-sizeof(*mesh),
                .reverse_winding = !document_boolean(conversion,node,"ccw")};
            status = sulfur_primitive_extrusion(&desc,NULL,&mesh->primitive);
            if (status == SULFUR_STATUS_INVALID_RANGE) status = geometry_limit(conversion,node,NULL,"NURBS sweep exceeds geometry limits");
            mesh->solid = document_boolean(conversion,node,"solid");
            mesh->geometry_type = node->type;
        }
    }
    free(points);
    free(spine.points);
    free(section.points);
    return status;
}

static uint32_t nurbs_set_root(struct x3d_binding *bindings, uint32_t key)
{
    uint32_t root = key;
    while (bindings[root / 2].nurbs_axis_root[root % 2] != root) {
        root = bindings[root / 2].nurbs_axis_root[root % 2];
    }
    while (key != root) {
        uint32_t *parent = &bindings[key / 2].nurbs_axis_root[key % 2];
        const uint32_t next = *parent;
        *parent = root;
        key = next;
    }
    return root;
}

static void nurbs_set_join(struct x3d_binding *bindings, uint32_t a, uint32_t b)
{
    a = nurbs_set_root(bindings,a);
    b = nurbs_set_root(bindings,b);
    if (a == b) return;
    if (a > b) {
        const uint32_t swap = a;
        a = b;
        b = swap;
    }
    bindings[b / 2].nurbs_axis_root[b % 2] = a;
    uint32_t *divisions = &bindings[a / 2].nurbs_divisions[a % 2];
    if (*divisions < bindings[b / 2].nurbs_divisions[b % 2]) *divisions = bindings[b / 2].nurbs_divisions[b % 2];
}

static sulfur_status nurbs_set_collect(struct conversion *conversion, const sulfur_x3d_node *set)
{
    enum { MAX_PATCHES = 64 };
    const sulfur_x3d_document *document = conversion->document;
    inspect_fields(conversion,set,"tessellationScale bboxCenter bboxSize");
    const float scale = document_number(conversion,set,"tessellationScale",1);
    if (!isfinite(scale) || scale < 0) return invalid_field(conversion,set,"tessellationScale","Expected a nonnegative scale");
    struct { const sulfur_x3d_node *node; struct x3d_nurbs patch; } members[MAX_PATCHES] = {0};
    unsigned count = 0;
    size_t control_budget = (64U << 20) / (sizeof(sulfur_vec3d) + sizeof(double));
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    struct x3d_binding *bindings = conversion->model->bindings;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document,set->first_child);
        child != NULL && status == SULFUR_STATUS_SUCCESS; child = sulfur_x3d_get_node(document,child->next_sibling)) {
        if (strcmp(child->type,"NurbsPatchSurface") != 0 && strcmp(child->type,"NurbsTrimmedSurface") != 0) {
            unsupported(conversion,child,NULL,"Unsupported NurbsSet member");
            continue;
        }
        const sulfur_x3d_node *node = resolved_node(conversion,child,"geometry",true);
        if (node == NULL) continue;
        bool seen = false;
        for (unsigned i = 0; i < count; ++i) seen |= members[i].node == node;
        if (seen) continue;
        if (count == MAX_PATCHES) {
            status = geometry_limit(conversion,set,"geometry","Too many patches in one NurbsSet");
            break;
        }
        const sulfur_x3d_node *control = NULL;
        for (const sulfur_x3d_node *value = sulfur_x3d_get_node(document,node->first_child);
            value != NULL && status == SULFUR_STATUS_SUCCESS; value = sulfur_x3d_get_node(document,value->next_sibling)) {
            if (strcmp(value->type,"Coordinate") == 0 || strcmp(value->type,"CoordinateDouble") == 0) {
                status = nurbs_child(conversion,value,"controlPoint",&control);
            }
        }
        if (status != SULFUR_STATUS_SUCCESS || control == NULL) continue;
        const sulfur_x3d_field *points = sulfur_x3d_find_field(document,control->id,"point");
        if (points != NULL && points->count > control_budget) {
            status = geometry_limit(conversion,set,"geometry","NurbsSet exceeds the combined control-point limit");
            break;
        }
        struct x3d_nurbs *patch = &members[count].patch;
        members[count++].node = node;
        status = x3d_nurbs_load(conversion,node,points,true,false,patch);
        if (patch->points != NULL) {
            const size_t stored = (size_t)patch->surface.u.count * patch->surface.v.count;
            if (stored > control_budget) status = geometry_limit(conversion,set,"geometry","NurbsSet exceeds the combined control-point limit");
            else control_budget -= stored;
        }
        for (unsigned a = 0; status == SULFUR_STATUS_SUCCESS && patch->points != NULL && a < 2; ++a) {
            const double requested = fmax(1,ceil((double)patch->subdivisions[a]*scale));
            if (requested > X3D_NURBS_SUBDIVISIONS) {
                status = geometry_limit(conversion,set,"tessellationScale","Coordinated tessellation exceeds the subdivision limit");
            } else {
                const uint32_t key = nurbs_set_root(bindings,2*node->id+a);
                uint32_t *value = &bindings[key / 2].nurbs_divisions[key % 2];
                if (*value < requested) *value = (uint32_t)requested;
            }
        }
    }
    for (unsigned a = 0; status == SULFUR_STATUS_SUCCESS && a < count; ++a) {
        if (members[a].patch.points == NULL) continue;
        for (unsigned b = a+1; b < count; ++b) {
            if (members[b].patch.points == NULL) continue;
            status = composition_status(conversion->composition);
            if (status != SULFUR_STATUS_SUCCESS) break;
            for (unsigned i = SULFUR_NURBS_MIN_U; i <= SULFUR_NURBS_MAX_V; ++i) {
                for (unsigned j = SULFUR_NURBS_MIN_U; j <= SULFUR_NURBS_MAX_V; ++j) {
                    if (sulfur_nurbs_boundaries_match(&members[a].patch.surface,i,&members[b].patch.surface,j)) {
                        nurbs_set_join(bindings,2*members[a].node->id+(i <= SULFUR_NURBS_MAX_U),
                            2*members[b].node->id+(j <= SULFUR_NURBS_MAX_U));
                    }
                }
            }
        }
    }
    for (unsigned i = 0; i < count; ++i) x3d_nurbs_destroy(&members[i].patch);
    return status;
}

static sulfur_status nurbs_sets(struct conversion *conversion, uint32_t count)
{
    struct x3d_binding *bindings = conversion->model->bindings;
    for (uint32_t i = 0; i < count; ++i) {
        bindings[i].nurbs_axis_root[0] = 2*i;
        bindings[i].nurbs_axis_root[1] = 2*i+1;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_x3d_node *node = sulfur_x3d_get_node(conversion->document,i);
        if (node == NULL || node->use != NULL || strcmp(node->type,"NurbsSet") != 0) continue;
        const sulfur_status status = nurbs_set_collect(conversion,node);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status nurbs_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    struct x3d_mesh *mesh)
{
    const bool surface = strcmp(node->type, "NurbsCurve") != 0;
    const bool trimmed = strcmp(node->type, "NurbsTrimmedSurface") == 0;
    const bool swung = strcmp(node->type, "NurbsSwungSurface") == 0;
    if (swung || strcmp(node->type, "NurbsSweptSurface") == 0) {
        return nurbs_sweep_from_document(conversion, node, swung, mesh);
    }
    inspect_fields(conversion, node, surface ? "solid weight uDimension vDimension uOrder vOrder uKnot vKnot "
        "uClosed vClosed uTessellation vTessellation" : "weight knot order closed tessellation");
    const sulfur_x3d_node *control = NULL, *texture = NULL;
    const sulfur_x3d_document *document = conversion->document;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document, node->first_child);
        child != NULL && status == SULFUR_STATUS_SUCCESS; child = sulfur_x3d_get_node(document, child->next_sibling)) {
        if (strcmp(child->type, "Coordinate") == 0 || strcmp(child->type, "CoordinateDouble") == 0) {
            status = nurbs_child(conversion, child, "controlPoint", &control);
        } else if (surface && (strcmp(child->type, "TextureCoordinate") == 0 || strcmp(child->type, "NurbsTextureCoordinate") == 0)) {
            status = nurbs_child(conversion, child, "texCoord", &texture);
        } else if (!trimmed || strcmp(child->type, "Contour2D") != 0) {
            unsupported(conversion, child, NULL, "Unsupported NURBS property");
        }
    }
    if (status != SULFUR_STATUS_SUCCESS || control == NULL) return status;
    if (generated_geometry_budget(conversion) <= sizeof(*mesh)) {
        return geometry_limit(conversion, node, NULL, "NURBS geometry exceeds the composition limit");
    }
    inspect_fields(conversion, control, "point");
    inspect_children(conversion, control);
    const sulfur_x3d_field *points = sulfur_x3d_find_field(document, control->id, "point");
    struct x3d_nurbs nurbs = {0}, tex = {0};
    status = x3d_nurbs_load(conversion, node, points, surface, false, &nurbs);
    double linear_knots[] = {0, 0, 1, 1};
    sulfur_vec3d linear_points[4];
    if (status == SULFUR_STATUS_SUCCESS && texture != NULL && nurbs.points != NULL) {
        inspect_children(conversion, texture);
        if (strcmp(texture->type, "NurbsTextureCoordinate") == 0) {
            inspect_fields(conversion, texture, "controlPoint weight uDimension vDimension uOrder vOrder uKnot vKnot");
            status = x3d_nurbs_load(conversion, texture, sulfur_x3d_find_field(document, texture->id, "controlPoint"),
                true, true, &tex);
        } else {
            inspect_fields(conversion, texture, "point mapping");
            const sulfur_x3d_field *uv = sulfur_x3d_find_field(document, texture->id, "point");
            if (uv != NULL && uv->count == 4) {
                for (uint32_t i = 0; i < 4; ++i) {
                    linear_points[i] = (sulfur_vec3d){uv->value.numbers[2 * i], uv->value.numbers[2 * i + 1], 0};
                }
                const sulfur_nurbs_axis linear = {linear_knots, 2, 2, 4};
                tex.surface = (sulfur_nurbs_surface){.u = linear, .v = linear, .control_points = linear_points};
            } else {
                conversion_warning(conversion, texture, "point", "Expected four texture corners in U-fast order",
                    SULFUR_X3D_DIAGNOSTIC_FIELD, false);
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && nurbs.points != NULL) {
        const sulfur_vec3d first = nurbs.points[0];
        if (fmax(fabs(first.x), fmax(fabs(first.y), fabs(first.z))) > 65536) {
            mesh->origin = first;
            mesh->rebased = true;
        }
        if (surface) {
            struct x3d_binding *bindings = conversion->model->bindings;
            for (unsigned a = 0; a < 2; ++a) {
                const uint32_t key = nurbs_set_root(bindings,2*node->id+a);
                const uint32_t divisions = bindings[key / 2].nurbs_divisions[key % 2];
                if (divisions != 0) nurbs.subdivisions[a] = divisions;
            }
        }
        sulfur_nurbs_tessellation settings = x3d_nurbs_options(conversion, mesh->origin, &nurbs);
        settings.texture = tex.surface.control_points != NULL ? &tex.surface : NULL;
        if (surface) {
            status = trimmed ? nurbs_trimmed_from_document(conversion, node, &nurbs.surface, &settings, &mesh->primitive) :
                sulfur_nurbs_surface_tessellate(&nurbs.surface, &settings, &mesh->primitive);
        } else {
            const sulfur_nurbs_curve curve = x3d_nurbs_curve(&nurbs);
            status = sulfur_nurbs_curve_tessellate(&curve, &settings, &mesh->primitive);
        }
        if (status == SULFUR_STATUS_INVALID_RANGE) {
            status = geometry_limit(conversion, node, NULL, "NURBS tessellation exceeds precision or geometry limits");
        }
        sulfur_x3d_binding *binding = &conversion->model->bindings[node->id].published;
        binding->coord = control->id;
        if (texture != NULL) binding->texcoord = texture->id;
        mesh->solid = surface && document_boolean(conversion, node, "solid");
        mesh->geometry_type = node->type;
        if (status == SULFUR_STATUS_SUCCESS && surface && !trimmed && mesh->primitive != NULL) {
            struct x3d_nurbs_geometry *geometry = calloc(1,sizeof(*geometry));
            if (geometry == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
            else {
                geometry->control = nurbs;
                geometry->texture = tex;
                geometry->settings = settings;
                geometry->settings.limits.cancelled = NULL;
                geometry->settings.limits.user = NULL;
                geometry->settings.texture = settings.texture != NULL ? &geometry->texture.surface : NULL;
                if (tex.surface.control_points == linear_points) {
                    memcpy(geometry->linear_points,linear_points,sizeof(linear_points));
                    memcpy(geometry->linear_knots,linear_knots,sizeof(linear_knots));
                    geometry->texture.surface.control_points = geometry->linear_points;
                    geometry->texture.surface.u.knots = geometry->linear_knots;
                    geometry->texture.surface.v.knots = geometry->linear_knots;
                }
                mesh->nurbs = geometry;
                return status;
            }
        }
    }
    x3d_nurbs_destroy(&tex);
    x3d_nurbs_destroy(&nurbs);
    return status;
}

static sulfur_status text_from_document(struct conversion *conversion, const sulfur_x3d_node *node, struct x3d_mesh *mesh)
{
    mesh->is_text = true;
    mesh->geometry_type = "Text";
    sulfur_x3d *model = conversion->model;
    const sulfur_x3d_document *document = conversion->document;
    mesh->routed_text = geometry_field_has_route(document,node,"string");
    const sulfur_x3d_node *style = NULL;
    inspect_fields(conversion, node, "string length maxExtent solid");
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document, node->first_child); child != NULL;
         child = sulfur_x3d_get_node(document, child->next_sibling)) {
        if (strcmp(child->type, "FontStyle") != 0) {
            unsupported(conversion, child, NULL, "Unsupported Text child");
            continue;
        }
        const sulfur_x3d_node *resolved = resolved_node(conversion, child, "fontStyle", true);
        if (resolved == NULL) continue;
        if (style != NULL) return invalid_field(conversion, child, "containerField", "Text has more than one FontStyle");
        style = resolved;
    }

    sulfur_spatial_text_options options = sulfur_spatial_text_options_default();
    sulfur_font_style face = SULFUR_FONT_PLAIN;
    struct x3d_binding *style_binding = style != NULL ? &model->bindings[style->id] : NULL;
    if (style_binding != NULL && style_binding->published.font_style == UINT32_MAX) {
        inspect_fields(conversion, style, "family style size spacing horizontal leftToRight topToBottom justify language");
        inspect_children(conversion, style);
        options.size = document_number(conversion, style, "size", 1);
        options.spacing = document_number(conversion, style, "spacing", 1);
        if (!(options.size > 0)) return invalid_field(conversion, style, "size", "FontStyle size must be positive");
        if (!(options.spacing >= 0)) return invalid_field(conversion, style, "spacing", "FontStyle spacing cannot be negative");
        options.horizontal = document_boolean(conversion, style, "horizontal");
        options.left_to_right = document_boolean(conversion, style, "leftToRight");
        options.top_to_bottom = document_boolean(conversion, style, "topToBottom");
        const sulfur_x3d_field *justify = sulfur_x3d_find_field(document, style->id, "justify");
        if (justify != NULL) {
            if (justify->count > 2) return invalid_field(conversion, style, "justify", "FontStyle accepts two alignment values");
            const char *names[] = {"BEGIN","FIRST","MIDDLE","END"};
            sulfur_text_alignment *alignment[] = {&options.major,&options.minor};
            for (size_t i = 0; i < justify->count; ++i) {
                const char *name = justify->value.strings[i];
                if (*name == '\0') continue;
                unsigned j = 0;
                while (j < sizeof(names) / sizeof(*names) && strcmp(name, names[j]) != 0) ++j;
                if (j == sizeof(names) / sizeof(*names)) {
                    return invalid_field(conversion, style, "justify", "Unknown FontStyle alignment");
                }
                *alignment[i] = (sulfur_text_alignment)j;
            }
        }
        const sulfur_x3d_field *font_style = sulfur_x3d_find_field(document, style->id, "style");
        if (font_style != NULL) {
            const char *name = font_style->value.strings[0];
            if (strcmp(name, "BOLD") == 0) face = SULFUR_FONT_BOLD;
            else if (strcmp(name, "ITALIC") == 0) face = SULFUR_FONT_ITALIC;
            else if (strcmp(name, "BOLDITALIC") == 0) face = SULFUR_FONT_BOLD_ITALIC;
            else if (*name != '\0' && strcmp(name, "PLAIN") != 0) {
                return invalid_field(conversion, style, "style", "Unknown FontStyle face");
            }
        }
        const sulfur_x3d_field *language = sulfur_x3d_find_field(document, style->id, "language");
        if (language != NULL && *language->value.strings[0] != '\0') {
            style_binding->language = strdup(language->value.strings[0]);
            if (style_binding->language == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            if (strcmp(style_binding->language, "en") != 0 && strncmp(style_binding->language, "en-", 3) != 0) {
                unsupported(conversion, style, "language", "Language-specific text shaping is unavailable");
            }
        }
        style_binding->text_options = options;
        style_binding->font_face = face;
        style_binding->published.font_style = style->id;
    } else if (style_binding != NULL) {
        options = style_binding->text_options;
        face = style_binding->font_face;
    }
    if (style != NULL) model->bindings[node->id].published.font_style = style->id;

    const sulfur_x3d_field *lengths = sulfur_x3d_find_field(document, node->id, "length");
    if (lengths != NULL) {
        for (size_t i = 0; i < lengths->count; ++i) {
            if (lengths->value.numbers[i] < 0) return invalid_field(conversion, node, "length", "Text length cannot be negative");
        }
    }
    options.max_extent = document_number(conversion, node, "maxExtent", 0);
    if (options.max_extent < 0) return invalid_field(conversion, node, "maxExtent", "Text maxExtent cannot be negative");
    const sulfur_x3d_field *solid = sulfur_x3d_find_field(document, node->id, "solid");
    options.solid = solid != NULL && solid->value.boolean;
    const sulfur_x3d_field *strings = sulfur_x3d_find_field(document, node->id, "string");
    if ((strings == NULL || strings->count == 0) && !mesh->routed_text) return SULFUR_STATUS_SUCCESS;

    sulfur_font *font = style_binding != NULL ? style_binding->font : NULL;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (font == NULL) {
        if (style_binding != NULL && style_binding->font_resolved) return SULFUR_STATUS_SUCCESS;
        const sulfur_x3d_field *families = style != NULL ? sulfur_x3d_find_field(document, style->id, "family") : NULL;
        if (conversion->composition->font_cache == NULL) {
            status = sulfur_font_cache_create(&conversion->composition->font_cache);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_font_cache_resolve(conversion->composition->font_cache, families != NULL ? families->value.strings : NULL,
                families != NULL ? families->count : 0, face, &font);
        }
        if (status == SULFUR_STATUS_UNSUPPORTED) {
            if (style_binding != NULL) style_binding->font_resolved = true;
            conversion_warning(conversion, style != NULL ? style : node, style != NULL ? "family" : NULL, "No compatible TrueType font",
                SULFUR_X3D_DIAGNOSTIC_DEPENDENCY, false);
            return SULFUR_STATUS_SUCCESS;
        }
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (style_binding != NULL) {
            style_binding->font = font;
            style_binding->font_resolved = true;
        }
    }

    const sulfur_mesh_limits limits = {.max_indices = 262144, .max_retained_bytes = 16U << 20, .max_temporary_bytes = 32U << 20};
    mesh->text_font = font;
    mesh->text_layout = options;
    status = sulfur_spatial_text_build(font, strings != NULL ? strings->value.strings : NULL, strings != NULL ? strings->count : 0,
        lengths != NULL ? lengths->value.numbers : NULL, lengths != NULL ? lengths->count : 0, &options, &limits, &mesh->text);
    if (status == SULFUR_STATUS_INVALID_RANGE) return geometry_limit(conversion, node, "string", "Text exceeds its layout or geometry limits");
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (mesh->text.missing_glyphs != 0) conversion_warning(conversion, node, "string", "Missing glyphs use the font's fallback character",
                SULFUR_X3D_DIAGNOSTIC_DEPENDENCY, true);
    if (mesh->text.mesh != NULL) {
        mesh->explicit_mesh = mesh->text.mesh;
        mesh->asset = *sulfur_mesh_view(mesh->text.mesh);
    } else if (mesh->routed_text) {
        mesh->sections[0] = (sulfur_mesh_section){.topology = SULFUR_MESH_TRIANGLES};
        mesh->asset.sections = mesh->sections;
        mesh->asset.section_count = 1;
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool same_geometry_fields(const sulfur_x3d_document *document,const sulfur_x3d_node *a,const sulfur_x3d_node *b)
{
    if (a->field_count != b->field_count) return false;
    for (size_t i = 0; i < a->field_count; ++i) {
        const sulfur_x3d_field *left = sulfur_x3d_get_field(document,a->first_field+i);
        const sulfur_x3d_field *right = sulfur_x3d_get_field(document,b->first_field+i);
        if (strcmp(left->name,right->name) != 0 || strcmp(left->raw,right->raw) != 0) return false;
    }
    return true;
}

static sulfur_status resolve_geometry(struct conversion *conversion, const sulfur_x3d_node *node)
{
    struct x3d_binding *binding = &conversion->model->bindings[node->id];
    if (binding->resource_ready) {
        return SULFUR_STATUS_SUCCESS;
    }
    binding->resource_ready = true;
    const sulfur_x3d_document *document = conversion->document;
    const uint32_t origin = x3d_document_original_node(document,node->id);
    const char *defining_source = x3d_document_node_source(document,node->id);
    if (origin != node->id && primitive_type(node->type) != X3D_UNKNOWN && node->first_child == UINT32_MAX) {
        for (struct x3d_mesh *candidate = conversion->model->meshes; candidate != NULL; candidate = candidate->next) {
            const sulfur_x3d_node *previous = sulfur_x3d_get_node(document,candidate->geometry_source);
            if (previous != NULL && x3d_document_original_node(document,previous->id) == origin &&
                x3d_document_node_source(document,previous->id) == defining_source &&
                same_geometry_fields(document,node,previous)) {
                binding->geometry = candidate;
                return SULFUR_STATUS_SUCCESS;
            }
        }
    }

    struct x3d_mesh *mesh = calloc(1, sizeof(*mesh));
    if (mesh == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    mesh->geometry_source = node->id;
    mesh->index = UINT32_MAX;
    const struct x3d_geometry_type *type = explicit_geometry(node->type);
    const enum x3d_planar_type planar = planar_geometry(node->type);
    sulfur_status status = strcmp(node->type, "Text") == 0 ? text_from_document(conversion, node, mesh) :
        strcmp(node->type, "ElevationGrid") == 0 ? elevation_from_document(conversion, node, mesh) :
        strcmp(node->type, "Extrusion") == 0 ? extrusion_from_document(conversion, node, mesh) :
        planar != X3D_PLANAR_NONE ? planar_from_document(conversion, node, planar, mesh) :
        nurbs_renderable(node->type) ?
            nurbs_from_document(conversion, node, mesh) :
        type == NULL ? geometry_from_document(conversion, node, mesh) :
            explicit_mesh_from_document(conversion, node, type, mesh);
    uint64_t bytes = sizeof(*mesh);
    if (mesh->nurbs != NULL)
        bytes += sizeof(*mesh->nurbs) + nurbs_retained_bytes(&mesh->nurbs->control) + nurbs_retained_bytes(&mesh->nurbs->texture);
    if (mesh->extrusion != NULL) {
        const sulfur_primitive_extrusion_desc *desc = &mesh->extrusion->desc;
        bytes += sizeof(*mesh->extrusion) + (uint64_t)desc->cross_section_count*sizeof(*desc->cross_section) +
            (uint64_t)desc->spine_count*sizeof(*desc->spine) + (uint64_t)desc->scale_count*sizeof(*desc->scales) +
            (uint64_t)desc->orientation_count*sizeof(*desc->orientations);
    }
    if (status == SULFUR_STATUS_SUCCESS && mesh->primitive != NULL) {
        status = sulfur_mesh_asset_from_primitive(mesh->primitive, mesh->sections,
            sizeof(mesh->sections) / sizeof(*mesh->sections), &mesh->asset);
        const sulfur_mesh_asset *asset = &mesh->asset;
        bytes += (uint64_t)asset->vertex_count * (2 * sizeof(sulfur_vec3f) + sizeof(sulfur_vec2f) +
            (asset->colors != NULL ? sizeof(sulfur_vec4f) : 0) + (asset->tangents != NULL ? sizeof(sulfur_vec4f) : 0) +
            (mesh->primitive->source_vertices != NULL ? sizeof(uint32_t) : 0) +
            (mesh->primitive->position_ids != NULL ? sizeof(uint32_t) : 0)) +
            (uint64_t)asset->index_count * sizeof(uint32_t) +
            (mesh->primitive->source_cells != NULL ? (uint64_t)(asset->index_count / 3U) * sizeof(uint32_t) : 0) +
            sizeof(*mesh->primitive) + mesh->primitive->section_count * sizeof(*mesh->primitive->sections);
    } else if (status == SULFUR_STATUS_SUCCESS && mesh->explicit_mesh != NULL) {
        sulfur_mesh_memory memory;
        status = sulfur_mesh_get_memory(mesh->explicit_mesh, &memory);
        if (status == SULFUR_STATUS_SUCCESS) {
            bytes += memory.retained_bytes;
        }
    }
    bytes += mesh->text.line_count * sizeof(*mesh->text.lines);
    if (status == SULFUR_STATUS_SUCCESS && mesh->extrusion != NULL && mesh->primitive != NULL) {
        size_t mapped;
        const size_t available = conversion->composition->config->composition.max_geometry_bytes -
            conversion->composition->geometry_bytes - conversion->model->geometry_bytes;
        status = sulfur_mesh_map_primitive_sources(mesh->primitive, bytes < available ? available - (size_t)bytes : 0,
            &mesh->extrusion->mappings, &mesh->extrusion->mapping_storage, &mapped);
        if (status == SULFUR_STATUS_INVALID_RANGE)
            status = geometry_limit(conversion, node, "crossSection", "Extrusion source maps exceed the composition limit");
        bytes += mapped;
    }
    if (status == SULFUR_STATUS_SUCCESS && (mesh->asset.section_count != 0 || mesh->is_text ||
        (mesh->extrusion != NULL && node->def != NULL))) {
        if (bytes > conversion->composition->config->composition.max_geometry_bytes -
        conversion->composition->geometry_bytes - conversion->model->geometry_bytes) {
            conversion_diagnostic(conversion->diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, node, NULL,
                "Generated X3D geometry exceeds the composition limit");
            status = SULFUR_STATUS_INVALID_RANGE;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            conversion->model->geometry_bytes += bytes;
            mesh->first_shape = UINT32_MAX;
            mesh->next = conversion->model->meshes;
            conversion->model->meshes = mesh;
            binding->geometry = mesh;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    sulfur_primitive_mesh_destroy(mesh->primitive);
    destroy_extrusion(mesh->extrusion);
    destroy_nurbs_geometry(mesh->nurbs);
    if (mesh->is_text) sulfur_spatial_text_destroy(&mesh->text);
    else sulfur_mesh_destroy(mesh->explicit_mesh);
    free(mesh);
    return status;
}

static sulfur_status shape_resources(struct conversion *conversion, const sulfur_x3d_node *shape,bool direct)
{
    const sulfur_x3d_document *document = conversion->document;
    const sulfur_x3d_node *geometry = direct ? shape : NULL, *appearance = NULL;
    if (!direct) inspect_fields(conversion, shape, "bboxCenter bboxSize visible castShadow");
    for (const sulfur_x3d_node *child = direct ? NULL : sulfur_x3d_get_node(document, shape->first_child); child != NULL;
         child = sulfur_x3d_get_node(document, child->next_sibling)) {
        if (primitive_type(child->type) != X3D_UNKNOWN || explicit_geometry(child->type) != NULL ||
            strcmp(child->type, "Text") == 0 || strcmp(child->type, "ElevationGrid") == 0 ||
            strcmp(child->type, "Extrusion") == 0 || planar_geometry(child->type) != X3D_PLANAR_NONE ||
            nurbs_renderable(child->type)) {
            const sulfur_x3d_node *resolved = resolved_node(conversion, child, "geometry", true);
            if (resolved != NULL && geometry != NULL) {
                return invalid_field(conversion, child, "containerField", "Shape can contain only one geometry");
            }
            if (resolved != NULL) {
                geometry = resolved;
            }
        } else if (strcmp(child->type, "Appearance") == 0) {
            const sulfur_x3d_node *resolved = resolved_node(conversion, child, "appearance", true);
            if (resolved != NULL && appearance != NULL) {
                return invalid_field(conversion, child, "containerField", "Shape can contain only one Appearance");
            }
            if (resolved != NULL) {
                appearance = resolved;
            }
        } else {
            unsupported(conversion, child, NULL, "Unsupported Shape child");
        }
    }

    struct x3d_binding *binding = &conversion->model->bindings[shape->id];
    sulfur_status status = resolve_appearance(conversion, appearance, &binding->published);
    if (status != SULFUR_STATUS_SUCCESS || geometry == NULL) {
        return status;
    }
    status = resolve_geometry(conversion, geometry);
    if (status == SULFUR_STATUS_SUCCESS) {
        struct x3d_mesh *mesh = conversion->model->bindings[geometry->id].geometry;
        binding->published.font_style = conversion->model->bindings[geometry->id].published.font_style;
        if (mesh != NULL && (mesh->asset.section_count != 0 || mesh->extrusion != NULL)) {
            binding->shape_geometry = mesh;
            binding->next_shape = mesh->first_shape;
            mesh->first_shape = shape->id;
        }
    }
    return status;
}

static void inspect_texture_mappings(struct conversion *conversion, const sulfur_x3d_binding *shape,
    const sulfur_mesh_asset *geometry)
{
    const sulfur_x3d *model = conversion->model;
    const uint32_t material_id = model->bindings[shape->appearance].source_material;
    if (material_id == UINT32_MAX) return;
    const struct x3d_binding *material = &model->bindings[material_id];
    if (material->texture_count == 0) return;
    const sulfur_x3d_document *document = conversion->document;
    const sulfur_x3d_field *transform_mapping = sulfur_x3d_find_field(document, shape->texture_transform, "mapping");
    for (uint32_t i = 0; i < material->texture_count; ++i) {
        const sulfur_x3d_material_texture *association = &material->textures[i];
        if (*association->mapping == '\0' || association->texture_node == UINT32_MAX) continue;
        sulfur_mesh_attribute_set coordinates;
        const bool coord_match = sulfur_mesh_asset_get_named_texcoords(geometry, association->mapping, &coordinates) ==
            SULFUR_STATUS_SUCCESS;
        const bool transform_match = transform_mapping != NULL &&
            strcmp(association->mapping, transform_mapping->value.strings[0]) == 0;
        if (coord_match && transform_match) continue;
        sulfur_x3d_scene_info *info = &conversion->model->info;
        if (info->mapping_fallback_count++ == 0) {
            char reason[160];
            snprintf(reason, sizeof(reason), "Mapping '%.*s' has no matching %s. Using the default selection.",
                70, association->mapping, coord_match ? "transform" : transform_match ? "coordinates" :
                    "coordinates or transform");
            conversion_diagnostic(&info->first_mapping_fallback, SULFUR_X3D_DIAGNOSTIC_REFERENCE,
                sulfur_x3d_get_node(document, material_id), association->field, reason);
        }
    }
}

static sulfur_scene_mesh scene_mesh_descriptor(const struct x3d_mesh *mesh)
{
    static const uint32_t front_slots[6] = {0};
    static const uint32_t back_slots[6] = {1, 1, 1, 1, 1, 1};
    return (sulfur_scene_mesh){.name = mesh->geometry_type != NULL ? mesh->geometry_type : "X3D primitive",
        .geometry = mesh->asset, .material_slots = front_slots, .shared_materials = mesh->shared_materials,
        .back_material_slots = back_slots,
        .source_mappings = mesh->extrusion != NULL ? &mesh->extrusion->mappings : NULL};
}

static sulfur_status publish_mesh(struct conversion *conversion, struct x3d_binding *resource,
    uint32_t *slots, uint32_t *used)
{
    sulfur_x3d *model = conversion->model;
    struct x3d_mesh *mesh = resource->geometry;
    uint32_t count = 0;
    for (uint32_t shape = mesh->first_shape; shape != UINT32_MAX; shape = model->bindings[shape].next_shape) {
        const sulfur_x3d_binding *binding = &model->bindings[shape].published;
        const uint32_t materials[] = {binding->material, binding->back_material};
        for (unsigned side = 0; side < 2; ++side) {
            const uint32_t material = materials[side];
            if (material != UINT32_MAX && slots[material] == UINT32_MAX) {
                slots[material] = count;
                used[count++] = material;
            }
        }
    }
    mesh->local_materials = calloc(count, sizeof(*mesh->local_materials));
    mesh->shared_materials = calloc(count, sizeof(*mesh->shared_materials));
    if (mesh->local_materials == NULL || mesh->shared_materials == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0; i < count; ++i) {
        mesh->shared_materials[i] = used[i];
        mesh->local_materials[i] = conversion->materials[used[i]];
    }
    if (mesh->explicit_mesh != NULL) {
        if (mesh->asset.section_count > sizeof(mesh->sections) / sizeof(*mesh->sections)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        memcpy(mesh->sections, mesh->asset.sections, mesh->asset.section_count * sizeof(*mesh->sections));
        mesh->asset.sections = mesh->sections;
    }
    for (uint32_t i = 0; i < mesh->asset.section_count; ++i) {
        mesh->sections[i].material = 0;
        if (mesh->primitive != NULL) {
            const bool surface = mesh->sections[i].topology == SULFUR_MESH_TRIANGLES;
            mesh->sections[i].double_sided = surface && !mesh->solid;
            mesh->sections[i].single_sided = surface && mesh->solid;
            mesh->sections[i].unlit_uses_emissive = !surface;
        }
    }
    const sulfur_x3d_field *mapping = sulfur_x3d_find_field(conversion->document, resource->published.texcoord, "mapping");
    mesh->asset.texcoord_name = mapping != NULL && mapping->value.strings[0][0] != '\0' ? mapping->value.strings[0] : NULL;
    mesh->asset.materials = mesh->local_materials;
    mesh->asset.material_count = count;
    mesh->asset.images = conversion->composition->images;
    mesh->asset.image_count = conversion->composition->image_count;
    const sulfur_scene_mesh descriptor = scene_mesh_descriptor(mesh);
    sulfur_status status = sulfur_scene_add_mesh(model->scene, &descriptor, &mesh->index);
    if (status == SULFUR_STATUS_SUCCESS) {
        resource->published.mesh = mesh->index;
    }
    for (uint32_t shape = mesh->first_shape; shape != UINT32_MAX && status == SULFUR_STATUS_SUCCESS;
         shape = model->bindings[shape].next_shape) {
        sulfur_x3d_binding *binding = &model->bindings[shape].published;
        sulfur_scene_node definition = *sulfur_scene_get_definition(model->scene, binding->definition);
        const uint32_t materials[] = {slots[binding->material],
            binding->back_material == UINT32_MAX ? UINT32_MAX : slots[binding->back_material]};
        definition.mesh = mesh->index;
        definition.materials = materials;
        definition.material_count = 2;
        definition.material_coverage = binding->coverage;
        if (binding->appearance != UINT32_MAX) {
            definition.appearance_texture = model->bindings[binding->appearance].texture;
            definition.line_width = model->bindings[binding->appearance].line_width;
            inspect_texture_mappings(conversion, binding, &mesh->asset);
        }
        if (binding->texture_transform != UINT32_MAX) {
            definition.appearance_texture_transform = &model->bindings[binding->texture_transform].uv_transform;
        }
        if (mesh->rebased) {
            definition.placement = (sulfur_scene_placement){.enabled = true, .position = mesh->origin};
        }
        status = sulfur_scene_set_definition(model->scene, binding->definition, &definition);
        binding->mesh = mesh->index;
        binding->coord = resource->published.coord;
        binding->normal = resource->published.normal;
        binding->color = resource->published.color;
        binding->texcoord = resource->published.texcoord;
    }
    for (uint32_t i = 0; i < count; ++i) {
        slots[used[i]] = UINT32_MAX;
    }
    return status;
}

static sulfur_status publish_resources(struct conversion *conversion)
{
    const uint32_t count = conversion->material_count;
    if (conversion->model->meshes == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    uint32_t *scratch = calloc((size_t)count, 2 * sizeof(*scratch));
    if (scratch == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0; i < count; ++i) {
        scratch[i] = UINT32_MAX;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < conversion->model->binding_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        struct x3d_binding *binding = &conversion->model->bindings[i];
        if (binding->geometry != NULL &&
            (binding->geometry->asset.section_count != 0 || binding->geometry->extrusion != NULL)) {
            if (binding->geometry->index == UINT32_MAX) status = publish_mesh(conversion,binding,scratch,scratch+count);
            else binding->published.mesh = binding->geometry->index;
        }
    }
    free(scratch);
    return status;
}

static sulfur_vec3d transform_vector(const struct conversion *conversion, const sulfur_x3d_node *node,
    const char *name, sulfur_vec3d fallback)
{
    const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document, node->id, name);
    return field == NULL ? fallback :
        (sulfur_vec3d){field->value.numbers[0], field->value.numbers[1], field->value.numbers[2]};
}

static sulfur_status transform_rotation(struct conversion *conversion, const sulfur_x3d_node *node,
    const char *name, sulfur_quatd *rotation)
{
    const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document, node->id, name);
    *rotation = sulfur_quatd_identity();
    if (field == NULL || field->value.numbers[3] == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    const double *values = field->value.numbers;
    const double angle = values[3] * conversion->angle_unit;
    const sulfur_status status =
        sulfur_quatd_from_axis_angle((sulfur_vec3d){values[0], values[1], values[2]}, angle, rotation);
    return status == SULFUR_STATUS_SUCCESS ? status :
        invalid_field(conversion, node, name, "A nonzero rotation requires a nonzero axis");
}

static sulfur_status spatial_transform(struct conversion *conversion, const sulfur_x3d_node *node,
    sulfur_scene_node *definition)
{
    sulfur_spatial_transform transform = {
        .translation = transform_vector(conversion, node, "translation", (sulfur_vec3d){0}),
        .center = transform_vector(conversion, node, "center", (sulfur_vec3d){0}),
        .scale = transform_vector(conversion, node, "scale", (sulfur_vec3d){1, 1, 1}),
    };
    sulfur_status status = transform_rotation(conversion, node, "rotation", &transform.rotation);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = transform_rotation(conversion, node, "scaleOrientation", &transform.scale_orientation);
    }
    sulfur_mat4d local;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_spatial_f64(&transform, &local);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_vec3d origin = {local.m[3], local.m[7], local.m[11]};
        status = sulfur_transform_relative_f32(local, origin, &definition->local);
        definition->placement = (sulfur_scene_placement){.enabled = true, .position = origin};
        definition->rest.rotation = (sulfur_quatf){(float)transform.rotation.x,(float)transform.rotation.y,
            (float)transform.rotation.z,(float)transform.rotation.w};
        definition->separate_rotation = true;
        definition->visible &= transform.scale.x != 0 && transform.scale.y != 0 && transform.scale.z != 0;
    }
    return status;
}

static sulfur_status bounds_hint(struct conversion *conversion, const sulfur_x3d_node *node,
    sulfur_x3d_binding *binding)
{
    const sulfur_vec3f center = document_vector(conversion, node, "bboxCenter", (sulfur_vec3f){0});
    const sulfur_vec3f size = document_vector(conversion, node, "bboxSize", (sulfur_vec3f){-1, -1, -1});
    if ((size.x < 0 || size.y < 0 || size.z < 0) && !(size.x == -1 && size.y == -1 && size.z == -1)) {
        return invalid_field(conversion, node, "bboxSize", "Bounds size must be nonnegative or -1 -1 -1");
    }
    binding->bounds_center = center;
    binding->bounds_size = size;
    binding->has_bounds = size.x >= 0;
    return SULFUR_STATUS_SUCCESS;
}

enum { X3D_SCENE_DEPTH = 256, X3D_SCENE_OCCURRENCES = 1048576 };

static sulfur_status viewpoint_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    uint32_t *definition);

static sulfur_light_type authored_light_type(const sulfur_x3d_node *node)
{
    if (strcmp(node->type, "DirectionalLight") == 0) return SULFUR_LIGHT_DIRECTIONAL;
    if (strcmp(node->type, "PointLight") == 0) return SULFUR_LIGHT_POINT;
    if (strcmp(node->type, "SpotLight") == 0) return SULFUR_LIGHT_SPOT;
    return SULFUR_LIGHT_UNSUPPORTED;
}

static sulfur_status navigation_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    sulfur_scene_navigation *out)
{
    inspect_fields(conversion,node,"type speed avatarSize visibilityLimit headlight transitionType transitionTime");
    inspect_children(conversion,node);
    sulfur_scene_navigation navigation = sulfur_scene_navigation_default();
    navigation.headlight = document_boolean(conversion,node,"headlight");
    navigation.speed = document_number(conversion,node,"speed",1);
    navigation.visibility_limit = document_number(conversion,node,"visibilityLimit",0);
    navigation.transition_time = document_number(conversion,node,"transitionTime",1);
    if (!isfinite(navigation.speed) || navigation.speed < 0) {
        return invalid_field(conversion,node,"speed","Navigation speed must be finite and nonnegative");
    }
    if (!isfinite(navigation.visibility_limit) || navigation.visibility_limit < 0) {
        return invalid_field(conversion,node,"visibilityLimit","Visibility limit must be finite and nonnegative");
    }
    if (!isfinite(navigation.transition_time) || navigation.transition_time < 0) {
        return invalid_field(conversion,node,"transitionTime","Transition time must be finite and nonnegative");
    }
    const sulfur_x3d_field *size = sulfur_x3d_find_field(conversion->document,node->id,"avatarSize");
    if (size != NULL) {
        double *dimensions[] = {&navigation.radius,&navigation.eye_height,&navigation.step_height};
        for (uint32_t i = 0; i < size->count && i < 3; ++i) {
            if (!isfinite(size->value.numbers[i]) || size->value.numbers[i] < 0) {
                return invalid_field(conversion,node,"avatarSize","Avatar sizes must be finite and nonnegative");
            }
            *dimensions[i] = size->value.numbers[i];
        }
    }
    const sulfur_x3d_field *modes = sulfur_x3d_find_field(conversion->document,node->id,"type");
    if (modes != NULL) {
        static const char *const names[] = {"EXAMINE","WALK","FLY","LOOKAT","NONE","ANY"};
        navigation.mode_count = 0;
        uint32_t seen = 0;
        for (uint32_t i = 0; i < modes->count; ++i) {
            unsigned j = 0;
            while (j < SULFUR_SCENE_NAV_MODE_COUNT && strcmp(modes->value.strings[i],names[j]) != 0) ++j;
            if (j == SULFUR_SCENE_NAV_MODE_COUNT) {
                unsupported(conversion,node,"type","Unimplemented navigation mode");
            } else if ((seen & (1U << j)) == 0) {
                seen |= 1U << j;
                navigation.modes[navigation.mode_count++] = (sulfur_scene_navigation_mode)j;
            }
        }
        if (navigation.mode_count == 0) {
            navigation.modes[0] = SULFUR_SCENE_NAV_NONE;
            navigation.mode_count = 1;
        }
    }
    const sulfur_x3d_field *transition = sulfur_x3d_find_field(conversion->document,node->id,"transitionType");
    for (uint32_t i = 0; transition != NULL && i < transition->count; ++i) {
        const char *type = transition->value.strings[i];
        if (strcmp(type,"TELEPORT") == 0) navigation.transition = SULFUR_SCENE_CAMERA_TELEPORT;
        else if (strcmp(type,"LINEAR") == 0) navigation.transition = SULFUR_SCENE_CAMERA_LINEAR;
        else if (strcmp(type,"ANIMATE") == 0) navigation.transition = SULFUR_SCENE_CAMERA_SMOOTH;
        else {
            unsupported(conversion,node,"transitionType","Unimplemented camera transition");
            continue;
        }
        break;
    }
    *out = navigation;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status background_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    bool textured, const sulfur_scene_environment **out)
{
    inspect_fields(conversion,node,textured ? "skyColor skyAngle groundColor groundAngle transparency" :
        "skyColor skyAngle groundColor groundAngle transparency frontUrl backUrl leftUrl rightUrl topUrl bottomUrl");
    const sulfur_x3d_document *document = conversion->document;
    const sulfur_x3d_field *colors[] = {sulfur_x3d_find_field(document,node->id,"skyColor"),
        sulfur_x3d_find_field(document,node->id,"groundColor")};
    const sulfur_x3d_field *angles[] = {sulfur_x3d_find_field(document,node->id,"skyAngle"),
        sulfur_x3d_find_field(document,node->id,"groundAngle")};
    const uint32_t count[] = {colors[0] != NULL ? colors[0]->count : 1, colors[1] != NULL ? colors[1]->count : 0};
    for (unsigned i = 0; i < 2; ++i) {
        const uint32_t angle_count = angles[i] != NULL ? angles[i]->count : 0;
        if ((count[i] == 0 ? angle_count != 0 : angle_count + 1 != count[i]) || count[i] > 1024) {
            return invalid_field(conversion,node,i == 0 ? "skyColor" : "groundColor",
                "Each gradient must provide one color beyond its angle count");
        }
    }
    struct x3d_background *background = calloc(1,sizeof(*background));
    if (background == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    conversion->model->bindings[node->id].background = background;
    background->stops = calloc(count[0]+count[1]+1,sizeof(*background->stops));
    if (background->stops == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    background->backdrop = (sulfur_environment_backdrop){.sky = background->stops, .sky_count = count[0],
        .ground = background->stops+count[0], .ground_count = count[1],
        .transparency = document_number(conversion,node,"transparency",0)};
    for (unsigned i = 0; i < 2; ++i) {
        sulfur_environment_color_stop *stops = background->stops + (i == 0 ? 0 : count[0]);
        for (uint32_t j = 0; j < count[i]; ++j) {
            if (colors[i] != NULL) {
                const double *rgb = colors[i]->value.numbers + 3*j;
                stops[j].color = (sulfur_vec3f){(float)rgb[0],(float)rgb[1],(float)rgb[2]};
                if (!sulfur_appearance_color_valid(stops[j].color) || rgb[0] > 1 || rgb[1] > 1 || rgb[2] > 1) {
                    return invalid_field(conversion,node,i == 0 ? "skyColor" : "groundColor","Colors must be in [0,1]");
                }
            }
            if (j != 0) {
                stops[j].angle = (float)(angles[i]->value.numbers[j-1]*conversion->angle_unit);
                if (stops[j].angle < stops[j-1].angle || stops[j].angle > (i == 0 ? SULFUR_MATH_PI_F32 : SULFUR_MATH_PI_F32*.5f)) {
                    return invalid_field(conversion,node,i == 0 ? "skyAngle" : "groundAngle",
                        "Gradient angles must be nondecreasing and within the sphere or hemisphere");
                }
            }
        }
    }
    const char *const url_names[] = {"rightUrl","leftUrl","topUrl","bottomUrl","backUrl","frontUrl"};
    const char *const texture_names[] = {"rightTexture","leftTexture","topTexture","bottomTexture","backTexture","frontTexture"};
    const struct composition *composition = conversion->composition;
    unsigned face_size = 128;
    if (!textured) {
        for (unsigned i = 0; i < SULFUR_ENVIRONMENT_FACE_COUNT; ++i) {
            struct x3d_binding image = {.texture = sulfur_mesh_map_default()};
            const sulfur_status status = resolve_texture_image(conversion,node,sulfur_x3d_find_field(document,node->id,url_names[i]),
                false,true,&image);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            if (image.texture.enabled) background->backdrop.faces[i] = composition->images[image.texture.image].image;
        }
    }
    unsigned seen = 0;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document,node->first_child); child != NULL;
        child = sulfur_x3d_get_node(document,child->next_sibling)) {
        if (strncmp(child->type,"Metadata",8) == 0) continue;
        unsigned face = 0;
        while (face < SULFUR_ENVIRONMENT_FACE_COUNT && (child->container_field == NULL ||
            strcmp(child->container_field,texture_names[face]) != 0)) ++face;
        if (!textured || face == SULFUR_ENVIRONMENT_FACE_COUNT ||
            (strcmp(child->type,"ImageTexture") != 0 && strcmp(child->type,"PixelTexture") != 0)) {
            unsupported(conversion,child,NULL,"Unsupported background child or texture source");
            continue;
        }
        if (seen & (1U << face)) return invalid_field(conversion,child,"containerField","Expected one texture per face");
        seen |= 1U << face;
        const sulfur_x3d_node *texture = resolved_node(conversion,child,texture_names[face],true);
        const sulfur_status status = resolve_texture(conversion,texture,true);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        const struct x3d_binding *binding = &conversion->model->bindings[texture->id];
        background->textures[face] = binding->texture.texture;
        if (binding->texture.enabled) {
            background->backdrop.faces[face] = composition->images[binding->texture.image].image;
            if (strcmp(texture->type,"PixelTexture") == 0) background->backdrop.nearest_faces |= 1U << face;
        }
    }
    for (unsigned i = 0; i < SULFUR_ENVIRONMENT_FACE_COUNT; ++i) {
        sulfur_image_info info;
        if (background->backdrop.faces[i] != NULL &&
            sulfur_image_get_info(background->backdrop.faces[i],&info) == SULFUR_STATUS_SUCCESS) {
            const unsigned extent = info.width > info.height ? info.width : info.height;
            while (face_size < extent && face_size < 512) face_size *= 2;
        }
    }
    background->source = (sulfur_environment_source){.type = SULFUR_ENVIRONMENT_BACKDROP, .backdrop = &background->backdrop};
    if (sulfur_environment_source_validate(&background->source) != SULFUR_STATUS_SUCCESS) {
        return invalid_field(conversion,node,"transparency","Transparency must be in [0,1]");
    }
    background->environment = sulfur_scene_environment_default(&background->source);
    background->environment.settings.background_transparency = background->backdrop.transparency;
    background->backdrop.transparency = 0;
    background->environment.quality.face_size = face_size;
    *out = &background->environment;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status fog_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    bool local, sulfur_fog *out)
{
    inspect_fields(conversion,node,local ? "color fogType visibilityRange enabled" : "color fogType visibilityRange");
    inspect_children(conversion,node);
    *out = (sulfur_fog){.color = document_vector(conversion,node,"color",(sulfur_vec3f){1,1,1}),
        .visibility_range = document_number(conversion,node,"visibilityRange",0),
        .enabled = !local || document_boolean(conversion,node,"enabled")};
    const sulfur_x3d_field *mode = sulfur_x3d_find_field(conversion->document,node->id,"fogType");
    if (mode != NULL) {
        if (strcmp(mode->value.strings[0],"EXPONENTIAL") == 0) out->mode = SULFUR_FOG_EXPONENTIAL;
        else if (strcmp(mode->value.strings[0],"LINEAR") != 0) {
            return invalid_field(conversion,node,"fogType","Expected LINEAR or EXPONENTIAL");
        }
    }
    if (!sulfur_fog_valid(out) || out->color.x > 1 || out->color.y > 1 || out->color.z > 1) {
        return invalid_field(conversion,node,"visibilityRange","Fog range and color must be within their stated limits");
    }
    return SULFUR_STATUS_SUCCESS;
}

static void copy_sensor_text(char *destination,size_t capacity,const char *source)
{
    size_t length = source != NULL ? strnlen(source,capacity-1) : 0;
    while (length != 0 && ((unsigned char)source[length] & 0xc0) == 0x80) --length;
    if (length != 0) memcpy(destination,source,length);
    destination[length] = '\0';
}

enum x3d_sensor_kind {
    SENSOR_NONE, SENSOR_TOUCH, SENSOR_PLANE, SENSOR_CYLINDER, SENSOR_SPHERE, SENSOR_KEY, SENSOR_STRING,
    SENSOR_PROXIMITY, SENSOR_VISIBILITY, SENSOR_TRANSFORM, SENSOR_COLLISION, SENSOR_ANCHOR,
};

static enum x3d_sensor_kind x3d_sensor_kind(const char *type)
{
    static const char *const names[] = {NULL,"TouchSensor","PlaneSensor","CylinderSensor","SphereSensor",
        "KeySensor","StringSensor","ProximitySensor","VisibilitySensor","TransformSensor","Collision"};
    for (unsigned i = 1; i < sizeof(names)/sizeof(names[0]); ++i) {
        if (strcmp(type,names[i]) == 0) return (enum x3d_sensor_kind)i;
    }
    return SENSOR_NONE;
}

struct x3d_sensor_config {
    enum x3d_sensor_kind kind;
    uint32_t target;
    bool enabled, auto_offset, deletion_allowed;
    sulfur_vec3d center, size, offset;
    sulfur_vec2d minimum, maximum;
    sulfur_quatd axis, orientation;
    double disk_angle, minimum_angle, maximum_angle, angle;
    char description[160];
    const char *anchor_source;
    const char *const *anchor_urls, *const *anchor_parameters;
    size_t anchor_url_count, anchor_parameter_count;
};

static bool hanim_transform(const char *type)
{
    return token_in("HAnimHumanoid HAnimJoint HAnimSite",type);
}

static bool event_utility(const char *type)
{
    return token_in("BooleanFilter TimeTrigger BooleanTrigger IntegerTrigger IntegerSequencer", type);
}

enum {
    X3D_AUDIO_SOURCE_BYTES = 16 << 20, X3D_AUDIO_DECODED_BYTES = 64 << 20, X3D_AUDIO_BLOCK_FRAMES = 4096,
    X3D_AUDIO_SOUND_LIMIT = 64, X3D_AUDIO_LISTENER_LIMIT = 8, X3D_AUDIO_STREAM_SECONDS = 30, X3D_AUDIO_STREAM_QUEUE_SECONDS = 2,
    X3D_AUDIO_GRAPH_NODES = 128, X3D_AUDIO_DELAY_BYTES = 64 << 20,
};

static sulfur_status mono_audio(const struct composition *composition, size_t used, sulfur_audio_decoder *decoder,
    const sulfur_audio_decoder_info *info, int16_t **samples, size_t *frames)
{
    sulfur_audio_format block_format = info->format;
    block_format.sample_type = SULFUR_AUDIO_SAMPLE_F32;
    block_format.layout = SULFUR_AUDIO_INTERLEAVED;
    sulfur_audio_buffer *block = NULL;
    sulfur_status status = sulfur_audio_buffer_create(&block_format,X3D_AUDIO_BLOCK_FRAMES,&block);
    sulfur_audio_buffer_view view;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_buffer_get_view(block,&view);
    const size_t limit = used < X3D_AUDIO_DECODED_BYTES ? (X3D_AUDIO_DECODED_BYTES - used) / sizeof(int16_t) : 0;
    size_t capacity = 0;
    *samples = NULL;
    *frames = 0;
    while (status == SULFUR_STATUS_SUCCESS) {
        size_t read = 0;
        status = sulfur_audio_decoder_read(decoder,&view,&read);
        if (status != SULFUR_STATUS_SUCCESS || read == 0) break;
        if (read > limit - *frames) {
            status = SULFUR_STATUS_INVALID_RANGE;
            break;
        }
        if (*frames + read > capacity) {
            size_t grown = capacity == 0 ? X3D_AUDIO_BLOCK_FRAMES * 16 : capacity * 2;
            if (grown > limit) grown = limit;
            if (grown < *frames + read) grown = *frames + read;
            int16_t *larger = realloc(*samples,grown * sizeof(*larger));
            if (larger == NULL) {
                status = SULFUR_STATUS_ALLOCATION_FAILED;
                break;
            }
            *samples = larger;
            capacity = grown;
        }
        float *interleaved = view.planes[0];
        sulfur_audio_buffer_view part = view;
        part.frames = read;
        sulfur_audio_buffer_view_downmix_mono(&part,interleaved);
        for (size_t f = 0; f < read; ++f)
            (*samples)[*frames + f] = (int16_t)lrintf(fmaxf(-1.0f,fminf(1.0f,interleaved[f])) * 32767.0f);
        *frames += read;
        if (read < X3D_AUDIO_BLOCK_FRAMES) break;
        if (composition != NULL) status = composition_status(composition);
    }
    sulfur_audio_buffer_destroy(block);
    if (status == SULFUR_STATUS_SUCCESS && *frames == 0) status = SULFUR_STATUS_INVALID_RANGE;
    if (status != SULFUR_STATUS_SUCCESS) {
        free(*samples);
        *samples = NULL;
    }
    return status;
}

static sulfur_status open_audio_decoder(const void *data, size_t size, sulfur_audio_decoder **decoder,
    sulfur_audio_decoder_info *info)
{
    sulfur_status status = sulfur_audio_decoder_load_memory(data, size, decoder);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_decoder_get_info(*decoder,info);
    return status;
}

static bool streams_audio(const sulfur_audio_decoder_info *info)
{
    return info->frame_count != SULFUR_AUDIO_UNKNOWN_FRAME_COUNT &&
        info->frame_count > (uint64_t)X3D_AUDIO_STREAM_SECONDS * info->format.sample_rate;
}

static sulfur_status keep_encoded_clip(size_t *used, const sulfur_asset_resource *resource,
    const sulfur_audio_decoder_info *info, struct x3d_audio_clip *clip)
{
    if (*used > X3D_AUDIO_DECODED_BYTES || resource->size > X3D_AUDIO_DECODED_BYTES - *used) return SULFUR_STATUS_INVALID_RANGE;
    clip->encoded = malloc(resource->size);
    if (clip->encoded == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    memcpy(clip->encoded,resource->data,resource->size);
    clip->encoded_size = resource->size;
    clip->duration = (double)info->frame_count / info->format.sample_rate;
    *used += resource->size;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status decode_audio_clip(const struct composition *composition, size_t *used, const sulfur_asset_resource *resource,
    struct x3d_audio_clip *clip)
{
    sulfur_audio_decoder *decoder = NULL;
    sulfur_audio_decoder_info info;
    sulfur_status status = open_audio_decoder(resource->data,resource->size,&decoder,&info);
    if (status == SULFUR_STATUS_SUCCESS && clip->kind == AUDIO_BUFFER) {
        sulfur_audio_format format = info.format;
        format.sample_type = SULFUR_AUDIO_SAMPLE_F32;
        format.layout = SULFUR_AUDIO_PLANAR;
        const size_t limit = X3D_AUDIO_DECODED_BYTES - *used;
        status = sulfur_audio_decoder_create_resource_limited(decoder,&format,limit,&clip->resource);
        sulfur_audio_decoder_destroy(decoder);
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_audio_buffer_view view;
            size_t bytes;
            sulfur_audio_resource_get_view(clip->resource,&view);
            sulfur_audio_format_storage_size(&view.format,view.frames,&bytes);
            *used += bytes;
            clip->duration = (double)view.frames / view.format.sample_rate;
        }
        return status;
    }
    if (status == SULFUR_STATUS_SUCCESS && streams_audio(&info)) {
        sulfur_audio_decoder_destroy(decoder);
        return keep_encoded_clip(used,resource,&info,clip);
    }
    int16_t *samples = NULL;
    size_t frames = 0;
    if (status == SULFUR_STATUS_SUCCESS) status = mono_audio(composition,*used,decoder,&info,&samples,&frames);
    sulfur_audio_decoder_destroy(decoder);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_audio_buffer_view view = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_S16,.layout = SULFUR_AUDIO_INTERLEAVED,
        .sample_rate = info.format.sample_rate,.channel_count = 1,.channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}},
        .planes = {samples},.frames = frames};
    status = sulfur_audio_resource_create(&view,&clip->resource);
    free(samples);
    if (status == SULFUR_STATUS_SUCCESS) {
        *used += frames * sizeof(int16_t);
        clip->duration = (double)frames / info.format.sample_rate;
    }
    return status;
}

static bool audio_clip_loaded(const struct x3d_audio_clip *clip)
{
    return clip->resource != NULL || clip->encoded != NULL;
}

static void resolve_audio_clip(struct conversion *conversion, const sulfur_x3d_node *node,
    struct x3d_audio_clip *clip)
{
    clip->duration = -1;
    const sulfur_x3d_field *url = sulfur_x3d_find_field(conversion->document,node->id,"url");
    if (url == NULL || url->count == 0 || !document_boolean(conversion,node,"load")) return;
    sulfur_x3d_document_diagnostic attempts[8];
    size_t attempt_count = 0, omitted = 0;
    for (size_t i = 0; i < url->count && !audio_clip_loaded(clip); ++i) {
        sulfur_asset_location location = {0};
        sulfur_asset_resource source = {0};
        sulfur_status status = composition_resource(conversion,node,i,X3D_AUDIO_SOURCE_BYTES,&source,&location);
        if (status == SULFUR_STATUS_SUCCESS && source.size == 0) status = SULFUR_STATUS_TRANSFER_FAILED;
        const bool retrieval = status != SULFUR_STATUS_SUCCESS;
        if (status == SULFUR_STATUS_SUCCESS) status = decode_audio_clip(conversion->composition,&conversion->model->audio_bytes,&source,clip);
        sulfur_x3d_document_diagnostic attempt = {0};
        if (status != SULFUR_STATUS_SUCCESS) resource_diagnostic_url(&attempt,&location,url->value.strings[i]);
        sulfur_asset_resource_release(&source);
        if (status == SULFUR_STATUS_SUCCESS) break;
        if (status == SULFUR_STATUS_ALLOCATION_FAILED || composition_status(conversion->composition) != SULFUR_STATUS_SUCCESS) break;
        if (attempt_count == sizeof(attempts)/sizeof(*attempts)) {
            ++omitted;
            continue;
        }
        char effective_url[sizeof(attempt.effective_url)];
        memcpy(effective_url,attempt.effective_url,sizeof(effective_url));
        const char *reason = location.failure_reason[0] != '\0' ? location.failure_reason :
            status == SULFUR_STATUS_UNSUPPORTED ? "No audio codec recognizes the data" : sulfur_status_string(status);
        conversion_diagnostic(&attempt,status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
            retrieval ? SULFUR_X3D_DIAGNOSTIC_IO : SULFUR_X3D_DIAGNOSTIC_RESOURCE_DECODING,node,"url",reason);
        snprintf(attempt.effective_url,sizeof(attempt.effective_url),"%s",effective_url);
        const char *source_name = x3d_document_url_source(conversion->document,node->id,"url",&attempt);
        if (source_name != NULL) snprintf(attempt.source,sizeof(attempt.source),"%s",source_name);
        attempts[attempt_count++] = attempt;
    }
    sulfur_x3d_scene_info *info = &conversion->model->info;
    for (size_t i = 0; i < attempt_count; ++i) {
        attempts[i].recovered = audio_clip_loaded(clip);
        record_diagnostic(conversion->model,&attempts[i]);
    }
    info->dropped_diagnostic_count += omitted;
}

static bool audio_source_node(const char *type)
{
    return token_in("AudioClip MovieTexture BufferAudioSource OscillatorSource MicrophoneSource ListenerPointSource StreamAudioSource",type);
}

static void destroy_stream_identifiers(struct x3d_stream_identifiers *identifiers)
{
    for (size_t i = 0; i < identifiers->count; ++i) free(identifiers->values[i]);
    free(identifiers->values);
}

static sulfur_status read_stream_identifiers(struct conversion *conversion,const sulfur_x3d_node *node,
    struct x3d_stream_identifiers *identifiers)
{
    const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document,node->id,"streamIdentifier");
    if (field == NULL || field->count == 0) return SULFUR_STATUS_SUCCESS;
    identifiers->values = calloc(field->count,sizeof(*identifiers->values));
    if (identifiers->values == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    for (size_t i = 0; i < field->count; ++i) {
        identifiers->values[i] = strdup(field->value.strings[i]);
        if (identifiers->values[i] == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        ++identifiers->count;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_audio_node_kind audio_processor_kind(const char *type)
{
    if (strcmp(type,"ChannelMerger") == 0) return SULFUR_AUDIO_NODE_CHANNEL_MERGER;
    if (strcmp(type,"ChannelSplitter") == 0) return SULFUR_AUDIO_NODE_CHANNEL_SPLITTER;
    if (strcmp(type,"ChannelSelector") == 0) return SULFUR_AUDIO_NODE_CHANNEL_SELECTOR;
    if (token_in("Gain StreamAudioDestination",type)) return SULFUR_AUDIO_NODE_GAIN;
    if (strcmp(type,"Delay") == 0) return SULFUR_AUDIO_NODE_DELAY;
    if (strcmp(type,"BiquadFilter") == 0) return SULFUR_AUDIO_NODE_BIQUAD;
    if (strcmp(type,"Convolver") == 0) return SULFUR_AUDIO_NODE_CONVOLVER;
    if (strcmp(type,"DynamicsCompressor") == 0) return SULFUR_AUDIO_NODE_COMPRESSOR;
    if (strcmp(type,"WaveShaper") == 0) return SULFUR_AUDIO_NODE_WAVESHAPER;
    if (strcmp(type,"Analyser") == 0) return SULFUR_AUDIO_NODE_ANALYSER;
    return 0;
}

static bool audio_processor_timed(sulfur_audio_node_kind kind)
{
    return kind == SULFUR_AUDIO_NODE_GAIN || kind == SULFUR_AUDIO_NODE_DELAY || kind == SULFUR_AUDIO_NODE_BIQUAD ||
        kind == SULFUR_AUDIO_NODE_CONVOLVER || kind == SULFUR_AUDIO_NODE_COMPRESSOR ||
        kind == SULFUR_AUDIO_NODE_WAVESHAPER || kind == SULFUR_AUDIO_NODE_ANALYSER;
}

static bool audio_group_node(const char *type)
{
    return token_in("Sound SpatialSound AudioDestination",type) || audio_processor_kind(type) != 0;
}

static const char *audio_string(const struct conversion *conversion,const sulfur_x3d_node *node,
    const char *field,const char *fallback)
{
    const sulfur_x3d_field *value = sulfur_x3d_find_field(conversion->document,node->id,field);
    return value != NULL && value->count != 0 ? value->value.strings[0] : fallback;
}

static bool audio_flag(const struct conversion *conversion,const sulfur_x3d_node *node,const char *field)
{
    const sulfur_x3d_field *value = sulfur_x3d_find_field(conversion->document,node->id,field);
    return value != NULL && value->value.boolean;
}

static sulfur_status audio_pcm_resource(const double *samples,size_t count,int32_t channels,double rate,
    size_t *used,struct x3d_audio_clip *clip)
{
    const sulfur_audio_channel order[] = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT,SULFUR_AUDIO_CHANNEL_FRONT_RIGHT,
        SULFUR_AUDIO_CHANNEL_FRONT_CENTER,SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY,SULFUR_AUDIO_CHANNEL_SIDE_LEFT,
        SULFUR_AUDIO_CHANNEL_SIDE_RIGHT,SULFUR_AUDIO_CHANNEL_BACK_LEFT,SULFUR_AUDIO_CHANNEL_BACK_RIGHT};
    if (channels <= 0 || (size_t)channels > sizeof(order)/sizeof(*order) || !(rate >= 1 && rate <= UINT32_MAX) ||
        trunc(rate) != rate || count % (size_t)channels != 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (count > (X3D_AUDIO_DECODED_BYTES - *used) / sizeof(float)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_audio_format format = {.layout = SULFUR_AUDIO_PLANAR,.sample_type = SULFUR_AUDIO_SAMPLE_F32,
        .sample_rate = (uint32_t)rate,.channel_count = (uint32_t)channels};
    memcpy(format.channels,order,(size_t)channels*sizeof(order[0]));
    if (channels == 1) format.channels[0] = SULFUR_AUDIO_CHANNEL_FRONT_CENTER;
    const size_t frames = count / (size_t)channels;
    sulfur_audio_buffer *buffer = NULL;
    sulfur_status status = sulfur_audio_buffer_create(&format,frames,&buffer);
    sulfur_audio_buffer_view view;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_buffer_get_view(buffer,&view);
    if (status == SULFUR_STATUS_SUCCESS) {
        for (int32_t channel = 0; channel < channels; ++channel) {
            float *output = view.planes[channel];
            for (size_t frame = 0; frame < frames; ++frame) {
                const double sample = samples[(size_t)channel * frames + frame];
                if (!isfinite(sample) || fabs(sample) > FLT_MAX) {
                    sulfur_audio_buffer_destroy(buffer);
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                output[frame] = (float)sample;
            }
        }
        status = sulfur_audio_resource_create(&view,&clip->resource);
    }
    sulfur_audio_buffer_destroy(buffer);
    if (status == SULFUR_STATUS_SUCCESS) {
        *used += count * sizeof(float);
        clip->duration = frames / rate;
    }
    return status;
}

static void audio_buffer_loop(const sulfur_x3d_document *document,const sulfur_x3d_node *node,
    struct x3d_audio_clip *clip)
{
    const sulfur_x3d_field *first_field = sulfur_x3d_find_field(document,node->id,"loopStart");
    const sulfur_x3d_field *end_field = sulfur_x3d_find_field(document,node->id,"loopEnd");
    const double first = first_field != NULL ? first_field->value.numbers[0] : 0;
    const double end = end_field != NULL ? end_field->value.numbers[0] : 0;
    sulfur_audio_buffer_view view;
    sulfur_audio_resource_get_view(clip->resource,&view);
    clip->loop_first = first >= clip->duration ? view.frames - 1 : (uint64_t)(first * view.format.sample_rate);
    clip->loop_end = end == 0 || end >= clip->duration ? view.frames : (uint64_t)(end * view.format.sample_rate);
    if (clip->loop_end <= clip->loop_first) clip->loop_end = view.frames;
}

static sulfur_status inline_audio_buffer(struct conversion *conversion,const sulfur_x3d_node *node,
    const sulfur_x3d_field *samples,struct x3d_audio_clip *clip)
{
    const sulfur_x3d_field *channels_field = sulfur_x3d_find_field(conversion->document,node->id,"numberOfChannels");
    const int32_t channels = channels_field != NULL ? channels_field->value.integers[0] : 0;
    const double rate = document_number(conversion,node,"sampleRate",0);
    const sulfur_status status = audio_pcm_resource(samples->value.numbers,samples->count,channels,rate,
        &conversion->model->audio_bytes,clip);
    return status == SULFUR_STATUS_INVALID_ARGUMENT ?
        invalid_field(conversion,node,"buffer","Buffer requires finite samples and a valid planar PCM format") : status;
}

static sulfur_status audio_waveform(struct conversion *conversion,const sulfur_x3d_node *source,
    struct x3d_audio_clip *clip)
{
    const sulfur_x3d_node *node = resolved_node(conversion,source,"periodicWave",true);
    if (node == NULL) return SULFUR_STATUS_SUCCESS;
    sulfur_x3d_binding *binding = &conversion->model->bindings[node->id].published;
    if (binding->definition == UINT32_MAX) {
        sulfur_scene_node definition = sulfur_scene_node_default();
        definition.id = node->id;
        definition.name = node->def != NULL ? node->def : node->type;
        sulfur_status status = sulfur_scene_add_definition(conversion->model->scene,&definition,&binding->definition);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    clip->wave_definition = binding->definition;
    inspect_fields(conversion,node,"description enabled optionsReal optionsImag type");
    inspect_children(conversion,node);
    if (!document_boolean(conversion,node,"enabled")) return SULFUR_STATUS_SUCCESS;
    const char *type = audio_string(conversion,node,"type","SQUARE");
    const char *const kinds[] = {"SINE","SQUARE","SAWTOOTH","TRIANGLE","CUSTOM"};
    for (size_t i = 0; i < sizeof(kinds)/sizeof(*kinds); ++i) {
        if (strcmp(type,kinds[i]) == 0) {
            clip->waveform = (sulfur_audio_oscillator_type)(SULFUR_AUDIO_OSCILLATOR_SINE + i);
            break;
        }
    }
    if (strcmp(type,"CUSTOM") != 0) {
        if (!token_in("SINE SQUARE SAWTOOTH TRIANGLE",type))
            return invalid_field(conversion,node,"type","Unknown periodic waveform");
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_x3d_field *real = sulfur_x3d_find_field(conversion->document,node->id,"optionsReal");
    const sulfur_x3d_field *imag = sulfur_x3d_find_field(conversion->document,node->id,"optionsImag");
    if (real == NULL || imag == NULL || real->count != imag->count || real->count < 2 || real->count > 4096) {
        return invalid_field(conversion,node,"optionsReal","Custom waves need matching coefficient arrays with 2 to 4096 terms");
    }
    const size_t count = real->count;
    float *coefficients = malloc(2U * count * sizeof(*coefficients));
    if (coefficients == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    for (size_t i = 0; i < count; ++i) {
        coefficients[i] = (float)real->value.numbers[i];
        coefficients[count+i] = (float)imag->value.numbers[i];
    }
    const sulfur_status status = sulfur_audio_periodic_wave_create(coefficients,coefficients+count,count,true,&clip->wave);
    free(coefficients);
    return status;
}

static sulfur_status audio_clip_definition(struct conversion *conversion, const sulfur_x3d_node *source, uint32_t *clip)
{
    *clip = UINT32_MAX;
    const char *container = source->container_field == NULL ? "source" : source->container_field;
    if (!token_in("source inputs children",container)) {
        unsupported(conversion,source,"containerField","Unsupported audio source placement");
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_x3d_node *node = resolved_node(conversion,source,container,true);
    if (node == NULL) return SULFUR_STATUS_SUCCESS;
    sulfur_x3d *model = conversion->model;
    for (uint32_t i = 0; i < model->audio_clip_count; ++i) {
        if (model->bindings[node->id].published.definition == model->audio_clips[i].definition) {
            *clip = i;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    const char *type = node->type;
    const enum x3d_audio_source_kind kind = strcmp(type,"BufferAudioSource") == 0 ? AUDIO_BUFFER :
        strcmp(type,"OscillatorSource") == 0 ? AUDIO_OSCILLATOR : strcmp(type,"MicrophoneSource") == 0 ? AUDIO_MICROPHONE :
        strcmp(type,"ListenerPointSource") == 0 ? AUDIO_LISTENER :
        strcmp(type,"StreamAudioSource") == 0 ? AUDIO_STREAM : AUDIO_CLIP;
    if (kind != AUDIO_CLIP && !x3d_version_four(conversion)) {
        unsupported(conversion,node,NULL,"This audio source requires X3D 4.0");
        return SULFUR_STATUS_SUCCESS;
    }
    inspect_fields(conversion,node,kind == AUDIO_BUFFER ?
        "description buffer bufferDuration channelCountMode channelInterpretation url loop loopStart loopEnd numberOfChannels sampleRate playbackRate detune "
        "startTime stopTime pauseTime resumeTime load gain enabled" : kind == AUDIO_OSCILLATOR ?
        "description frequency detune startTime stopTime pauseTime resumeTime gain enabled" : kind == AUDIO_MICROPHONE ?
        "description mediaDeviceID startTime stopTime pauseTime resumeTime gain enabled" : kind == AUDIO_LISTENER ?
        "description position orientation trackCurrentView dopplerEnabled interauralDistance startTime stopTime pauseTime "
        "resumeTime gain enabled" : kind == AUDIO_STREAM ?
        "description streamIdentifier channelCountMode channelInterpretation startTime stopTime pauseTime resumeTime gain enabled" :
        "description url loop pitch speed startTime stopTime pauseTime resumeTime load gain enabled repeatS repeatT");
    if (kind != AUDIO_OSCILLATOR) inspect_children(conversion,node);
    if (model->audio_clip_count == model->audio_clip_capacity) {
        const uint32_t capacity = model->audio_clip_capacity == 0 ? 4 : model->audio_clip_capacity * 2;
        struct x3d_audio_clip *clips = realloc(model->audio_clips,capacity * sizeof(*clips));
        if (clips == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        model->audio_clips = clips;
        model->audio_clip_capacity = capacity;
    }
    const char *speed_field = kind == AUDIO_BUFFER ? "playbackRate" : strcmp(type,"MovieTexture") == 0 ? "speed" : "pitch";
    struct x3d_audio_clip entry = {.kind = kind,.wave_definition = UINT32_MAX,.pitch = document_number(conversion,node,speed_field,1.0f),
        .gain = kind == AUDIO_LISTENER ? 1.f : document_number(conversion,node,"gain",1.0f),
        .frequency = document_number(conversion,node,"frequency",440.f),.detune = document_number(conversion,node,"detune",0.f),
        .waveform = SULFUR_AUDIO_OSCILLATOR_SINE,.orientation = sulfur_quatd_identity()};
    if (kind == AUDIO_LISTENER) {
        const sulfur_x3d_field *gain = sulfur_x3d_find_field(conversion->document,node->id,"gain");
        entry.gain = gain == NULL ? 1.f : (float)gain->value.integers[0];
    }
    entry.loop = kind >= AUDIO_OSCILLATOR || audio_flag(conversion,node,"loop");
    const double speed = entry.pitch * exp2((kind == AUDIO_BUFFER ? entry.detune : 0.f) / 1200.0);
    if (!(fabs(speed) <= SULFUR_AUDIO_MAX_PITCH && (kind == AUDIO_BUFFER || speed > 0))) {
        conversion_warning(conversion,node,speed_field,
            "Playback speed is outside the Audio sound range",SULFUR_X3D_DIAGNOSTIC_FIELD, true);
        entry.pitch = 1.f;
        if (kind == AUDIO_BUFFER) entry.detune = 0.f;
    }
    if (!(isfinite(entry.gain) && entry.gain >= 0.f))
        return invalid_field(conversion,node,"gain","Audio gain must be finite and nonnegative");
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (kind == AUDIO_BUFFER) {
        const char *mode = audio_string(conversion,node,"channelCountMode","MAX");
        if (!token_in("EXPLICIT CLAMPED_MAX MAX",mode))
            return invalid_field(conversion,node,"channelCountMode","Unknown audio channel count mode");
        const char *interpretation = audio_string(conversion,node,"channelInterpretation","SPEAKERS");
        if (!token_in("SPEAKERS DISCRETE",interpretation))
            return invalid_field(conversion,node,"channelInterpretation","Unknown audio channel interpretation");
        const sulfur_x3d_field *samples = sulfur_x3d_find_field(conversion->document,node->id,"buffer");
        if (samples != NULL && samples->count != 0) status = inline_audio_buffer(conversion,node,samples,&entry);
        else resolve_audio_clip(conversion,node,&entry);
        if (status == SULFUR_STATUS_SUCCESS && entry.resource != NULL) {
            const double first = document_number(conversion,node,"loopStart",0);
            const double end = document_number(conversion,node,"loopEnd",0);
            if (!(isfinite(first) && first >= 0 && isfinite(end) && end >= 0)) {
                status = invalid_field(conversion,node,"loopStart","Loop times must be finite and nonnegative");
            } else audio_buffer_loop(conversion->document,node,&entry);
        }
    } else if (kind == AUDIO_OSCILLATOR) {
        if (!(isfinite(entry.frequency) && entry.frequency >= 0.f) || !isfinite(entry.detune))
            return invalid_field(conversion,node,"frequency","Oscillator frequency must be finite and nonnegative");
        bool wave_set = false;
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(conversion->document,node->first_child);
             child != NULL && status == SULFUR_STATUS_SUCCESS; child = sulfur_x3d_get_node(conversion->document,child->next_sibling)) {
            if (metadata_node(child)) continue;
            if (strcmp(child->type,"PeriodicWave") == 0 && !wave_set) {
                status = audio_waveform(conversion,child,&entry);
                wave_set = true;
            } else unsupported(conversion,child,NULL,"Unsupported OscillatorSource child");
        }
    } else if (kind == AUDIO_MICROPHONE) {
        entry.device = strdup(audio_string(conversion,node,"mediaDeviceID",""));
        if (entry.device == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    } else if (kind == AUDIO_STREAM) {
        status = read_stream_identifiers(conversion,node,&entry.identifiers);
    } else if (kind == AUDIO_LISTENER) {
        const sulfur_vec3f position = document_vector(conversion,node,"position",(sulfur_vec3f){0});
        entry.position = (sulfur_vec3d){position.x,position.y,position.z};
        entry.track_view = audio_flag(conversion,node,"trackCurrentView");
        const sulfur_x3d_field *orientation = sulfur_x3d_find_field(conversion->document,node->id,"orientation");
        if (orientation != NULL) {
            const double *values = orientation->value.numbers;
            if (values[3] != 0) status = sulfur_quatd_from_axis_angle((sulfur_vec3d){values[0],values[1],values[2]},
                values[3],&entry.orientation);
        }
        entry.doppler = audio_flag(conversion,node,"dopplerEnabled");
        if (document_number(conversion,node,"interauralDistance",0) != 0)
            unsupported(conversion,node,"interauralDistance","The host renderer supplies the binaural profile");
    } else resolve_audio_clip(conversion,node,&entry);

    const double playback_rate = entry.pitch * exp2((kind == AUDIO_BUFFER ? entry.detune : 0.f) / 1200.0);
    sulfur_time_sensor_inputs inputs = {.cycle_interval = entry.duration > 0 && playback_rate != 0 ?
        entry.duration / fabs(playback_rate) : 1,
        .enabled = document_boolean(conversion,node,"enabled"),.loop = entry.loop || playback_rate == 0};
    const char *const names[] = {"startTime","stopTime","pauseTime","resumeTime"};
    double *values[] = {&inputs.start_time,&inputs.stop_time,&inputs.pause_time,&inputs.resume_time};
    for (unsigned i = 0; i < sizeof(names)/sizeof(names[0]); ++i) {
        const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document,node->id,names[i]);
        if (field != NULL) *values[i] = field->value.numbers[0];
    }
    sulfur_scene_node definition = sulfur_scene_node_default();
    definition.id = node->id;
    definition.name = node->def != NULL ? node->def : node->type;
    definition.time_sensor = &inputs;
    const sulfur_x3d_field *description = sulfur_x3d_find_field(conversion->document,node->id,"description");
    definition.time_sensor_description = description != NULL ? description->value.strings[0] : "";
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_add_definition(model->scene,&definition,&entry.definition);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_audio_resource_destroy(entry.resource);
        sulfur_audio_periodic_wave_destroy(entry.wave);
        free(entry.device);
        free(entry.encoded);
        destroy_stream_identifiers(&entry.identifiers);
        return status;
    }
    model->bindings[node->id].published.definition = entry.definition;
    *clip = model->audio_clip_count;
    model->audio_clips[model->audio_clip_count++] = entry;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status spatial_definition(struct conversion *conversion,const sulfur_x3d_node *source,
    const char *container,uint32_t depth,uint32_t *out);

static sulfur_audio_channel_count_mode audio_channel_count_mode(const char *name)
{
    if (strcmp(name,"MAX") == 0) return SULFUR_AUDIO_CHANNELS_MAX;
    if (strcmp(name,"CLAMPED_MAX") == 0) return SULFUR_AUDIO_CHANNELS_CLAMPED_MAX;
    if (strcmp(name,"EXPLICIT") == 0) return SULFUR_AUDIO_CHANNELS_EXPLICIT;
    return 0;
}

static sulfur_audio_channel_interpretation audio_channel_interpretation(const char *name)
{
    if (strcmp(name,"SPEAKERS") == 0) return SULFUR_AUDIO_INTERPRETATION_SPEAKERS;
    if (strcmp(name,"DISCRETE") == 0) return SULFUR_AUDIO_INTERPRETATION_DISCRETE;
    return 0;
}

static sulfur_audio_biquad_type audio_filter_type(const char *name)
{
    const char *const names[] = {"LOWPASS","HIGHPASS","BANDPASS","LOWSHELF","HIGHSHELF","PEAKING","NOTCH","ALLPASS"};
    for (size_t i = 0; i < sizeof(names)/sizeof(*names); ++i) {
        if (strcmp(name,names[i]) == 0) return (sulfur_audio_biquad_type)(SULFUR_AUDIO_BIQUAD_LOWPASS + i);
    }
    return 0;
}

static const char *const compressor_fields[] = {"threshold","knee","ratio","attack","release"};
static const sulfur_audio_param compressor_parameters[] = {
    SULFUR_AUDIO_PARAM_THRESHOLD,SULFUR_AUDIO_PARAM_KNEE,SULFUR_AUDIO_PARAM_RATIO,
    SULFUR_AUDIO_PARAM_ATTACK,SULFUR_AUDIO_PARAM_RELEASE,
};

static sulfur_status audio_processor_samples(struct conversion *conversion,const sulfur_x3d_node *node,
    struct x3d_audio_processor *processor)
{
    const bool curve = processor->kind == SULFUR_AUDIO_NODE_WAVESHAPER;
    const char *name = curve ? "curve" : "buffer";
    const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document,node->id,name);
    if (field == NULL || field->count == 0) return SULFUR_STATUS_SUCCESS;
    if ((curve && field->count < 2) || field->count > X3D_AUDIO_SOURCE_BYTES/sizeof(float) ||
        field->count > (X3D_AUDIO_DECODED_BYTES-conversion->model->audio_bytes)/sizeof(float))
        return invalid_field(conversion,node,name,"Invalid Audio graph sample array size");
    for (size_t i = 0; i < field->count; ++i) {
        if (!isfinite(field->value.numbers[i]) || fabs(field->value.numbers[i]) > FLT_MAX)
            return invalid_field(conversion,node,name,"Audio graph samples must be finite float values");
    }
    processor->samples = malloc(field->count*sizeof(float));
    if (processor->samples == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    for (size_t i = 0; i < field->count; ++i) processor->samples[i] = (float)field->value.numbers[i];
    processor->sample_count = field->count;
    conversion->model->audio_bytes += field->count*sizeof(float);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status audio_processor_fields(struct conversion *conversion,const sulfur_x3d_node *node,
    struct x3d_audio_processor *processor,sulfur_time_sensor_inputs *timer)
{
    processor->channels = (sulfur_audio_channel_config){
        .channel_count = 2,
        .mode = audio_channel_count_mode(audio_string(conversion,node,"channelCountMode","MAX")),
        .interpretation = audio_channel_interpretation(audio_string(conversion,node,"channelInterpretation","SPEAKERS")),
    };
    if (processor->channels.mode == 0)
        return invalid_field(conversion,node,"channelCountMode","Unknown audio channel count mode");
    if (processor->channels.interpretation == 0)
        return invalid_field(conversion,node,"channelInterpretation","Unknown audio channel interpretation");
    const bool stream = strcmp(node->type,"StreamAudioDestination") == 0;
    const bool timed = !stream && audio_processor_timed(processor->kind);
    const char *const extra = stream ? "mediaDeviceID streamIdentifier" : processor->kind == SULFUR_AUDIO_NODE_CHANNEL_SELECTOR ? "channelSelection" :
        processor->kind == SULFUR_AUDIO_NODE_CHANNEL_SPLITTER ? "outputs" :
        processor->kind == SULFUR_AUDIO_NODE_DELAY ? "delayTime maxDelayTime" :
        processor->kind == SULFUR_AUDIO_NODE_BIQUAD ? "frequency detune qualityFactor type tailTime" :
        processor->kind == SULFUR_AUDIO_NODE_CONVOLVER ? "buffer normalize tailTime" :
        processor->kind == SULFUR_AUDIO_NODE_COMPRESSOR ? "threshold knee ratio attack release tailTime" :
        processor->kind == SULFUR_AUDIO_NODE_WAVESHAPER ? "curve oversample tailTime" :
        processor->kind == SULFUR_AUDIO_NODE_ANALYSER ? "fftSize minDecibels maxDecibels smoothingTimeConstant tailTime" :
        processor->kind == SULFUR_AUDIO_NODE_GAIN ? "tailTime" : "";
    char fields[228];
    snprintf(fields,sizeof(fields),"children description enabled gain channelInterpretation channelCountMode %s %s",
        timed ? "startTime stopTime pauseTime resumeTime" : "",extra);
    inspect_fields(conversion,node,fields);
    processor->gain = document_number(conversion,node,"gain",1.f);
    if (!isfinite(processor->gain)) return invalid_field(conversion,node,"gain","Audio gain must be finite");
    if (processor->kind == SULFUR_AUDIO_NODE_CHANNEL_SELECTOR) {
        const sulfur_x3d_field *selection = sulfur_x3d_find_field(conversion->document,node->id,"channelSelection");
        if (selection != NULL && (selection->value.integers[0] < 0 ||
            selection->value.integers[0] >= SULFUR_AUDIO_MAX_CHANNELS))
            return invalid_field(conversion,node,"channelSelection","Channel index is outside the Audio graph range");
        processor->selected_channel = selection != NULL ? (uint32_t)selection->value.integers[0] : 0;
    }
    if (processor->kind == SULFUR_AUDIO_NODE_DELAY) {
        const sulfur_x3d_field *maximum = sulfur_x3d_find_field(conversion->document,node->id,"maxDelayTime");
        const sulfur_x3d_field *delay = sulfur_x3d_find_field(conversion->document,node->id,"delayTime");
        processor->max_delay = maximum != NULL ? maximum->value.numbers[0] : 1;
        processor->delay = delay != NULL ? delay->value.numbers[0] : 0;
        if (!(processor->max_delay >= 0 && processor->max_delay <= 180))
            return invalid_field(conversion,node,"maxDelayTime","Audio graph delay capacity must be between 0 and 180 seconds");
        if (!(processor->delay >= 0 && processor->delay <= processor->max_delay))
            return invalid_field(conversion,node,"delayTime","Delay must be between zero and maxDelayTime");
    }
    if (processor->kind == SULFUR_AUDIO_NODE_BIQUAD) {
        processor->filter = audio_filter_type(audio_string(conversion,node,"type","LOWPASS"));
        processor->gain = document_number(conversion,node,"gain",1.f);
        processor->frequency = document_number(conversion,node,"frequency",350.f);
        processor->detune = document_number(conversion,node,"detune",0.f);
        processor->quality = document_number(conversion,node,"qualityFactor",1.f);
        if (processor->filter == 0) return invalid_field(conversion,node,"type","Unknown biquad filter type");
        if (!isfinite(processor->frequency) || processor->frequency < 0 || !isfinite(processor->detune) ||
            !isfinite(processor->quality) || processor->quality < 0)
            return invalid_field(conversion,node,"frequency","Biquad frequency and quality must be finite and nonnegative");
    }
    if (processor->kind == SULFUR_AUDIO_NODE_ANALYSER) {
        const sulfur_x3d_field *fft = sulfur_x3d_find_field(conversion->document,node->id,"fftSize");
        processor->analyser = (sulfur_audio_analyser_config){.fft_size = fft == NULL ? 2048 : (uint32_t)fft->value.integers[0],
            .min_decibels = document_number(conversion,node,"minDecibels",-100),
            .max_decibels = document_number(conversion,node,"maxDecibels",-30),
            .smoothing = document_number(conversion,node,"smoothingTimeConstant",0.8f)};
        if (!sulfur_audio_analyser_config_valid(&processor->analyser))
            return invalid_field(conversion,node,"fftSize","Invalid analyser FFT size, decibel interval, or smoothing");
    }
    if (processor->kind == SULFUR_AUDIO_NODE_COMPRESSOR) {
        const float defaults[] = {-24,30,12,0.003f,0.25f};
        for (size_t i = 0; i < sizeof(defaults)/sizeof(*defaults); ++i) {
            processor->dynamics[i] = document_number(conversion,node,compressor_fields[i],defaults[i]);
            if (!isfinite(processor->dynamics[i]))
                return invalid_field(conversion,node,compressor_fields[i],"Compressor parameter must be finite");
        }
    }
    if (processor->kind == SULFUR_AUDIO_NODE_WAVESHAPER) {
        const char *oversample = audio_string(conversion,node,"oversample","NONE");
        if (!token_in("NONE 2X 4X",oversample)) return invalid_field(conversion,node,"oversample","Unknown oversampling mode");
        processor->oversample = strcmp(oversample,"2X") == 0 ? 2 : strcmp(oversample,"4X") == 0 ? 4 : 1;
    }
    if (processor->kind == SULFUR_AUDIO_NODE_CONVOLVER) {
        const sulfur_x3d_field *normalize = sulfur_x3d_find_field(conversion->document,node->id,"normalize");
        processor->normalize = normalize != NULL && normalize->value.boolean;
    }
    if (document_number(conversion,node,"tailTime",0) != 0)
        unsupported(conversion,node,"tailTime","The Audio graph uses the native processing tail");
    if (timed) {
        *timer = (sulfur_time_sensor_inputs){.cycle_interval = 1,.enabled = document_boolean(conversion,node,"enabled"),.loop = true};
        const char *const names[] = {"startTime","stopTime","pauseTime","resumeTime"};
        double *values[] = {&timer->start_time,&timer->stop_time,&timer->pause_time,&timer->resume_time};
        for (size_t i = 0; i < sizeof(names)/sizeof(*names); ++i) {
            const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document,node->id,names[i]);
            if (field != NULL) *values[i] = field->value.numbers[0];
        }
    }
    if (processor->kind == SULFUR_AUDIO_NODE_CONVOLVER || processor->kind == SULFUR_AUDIO_NODE_WAVESHAPER)
        return audio_processor_samples(conversion,node,processor);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status sound_definition(struct conversion *conversion,const sulfur_x3d_node *node,
    sulfur_scene_node *definition,uint32_t depth,uint32_t *out)
{
    sulfur_x3d *model = conversion->model;
    const bool destination = strcmp(node->type,"AudioDestination") == 0;
    const bool advanced = strcmp(node->type,"SpatialSound") == 0;
    const bool stream = strcmp(node->type,"StreamAudioDestination") == 0;
    const sulfur_audio_node_kind processor = audio_processor_kind(node->type);
    if (processor == 0) inspect_fields(conversion,node,destination ?
        "description enabled gain channelCountMode channelInterpretation maxChannelCount mediaDeviceID" : advanced ?
        "description enabled gain direction intensity location priority spatialize referenceDistance maxDistance rolloffFactor "
        "distanceModel coneInnerAngle coneOuterAngle coneOuterGain dopplerEnabled enableHRTF" :
        "direction intensity location maxBack maxFront minBack minFront priority spatialize description enabled");
    struct x3d_sound entry = {.enabled = document_boolean(conversion,node,"enabled"),.destination = destination,
        .intensity = document_number(conversion,node,"intensity",1),
        .priority = document_number(conversion,node,"priority",0),.emitter = sulfur_scene_audio_emitter_default(),
        .processor.kind = processor,.stream_destination = stream};
    sulfur_scene_audio_emitter *emitter = &entry.emitter;
    if (processor == 0) emitter->gain = document_number(conversion,node,"gain",1);
    if (!(isfinite(emitter->gain) && emitter->gain >= 0))
        return invalid_field(conversion,node,"gain","Audio gain must be finite and nonnegative");
    if (!(entry.intensity >= 0 && entry.intensity <= 1)) {
        conversion_warning(conversion,node,"intensity","Sound intensity must be between 0 and 1",SULFUR_X3D_DIAGNOSTIC_FIELD, true);
        entry.intensity = fmaxf(0,fminf(1,isfinite(entry.intensity) ? entry.intensity : 1));
    }
    if (!(entry.priority >= 0 && entry.priority <= 1))
        return invalid_field(conversion,node,"priority","Sound priority must be between 0 and 1");
    sulfur_time_sensor_inputs timer;
    if (processor != 0) {
        const sulfur_status parsed = audio_processor_fields(conversion,node,&entry.processor,&timer);
        if (parsed != SULFUR_STATUS_SUCCESS) return parsed;
        if (!stream && audio_processor_timed(processor)) definition->time_sensor = &timer;
        if (stream) {
            entry.device = strdup(audio_string(conversion,node,"mediaDeviceID",""));
            if (entry.device == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            const sulfur_status identifiers = read_stream_identifiers(conversion,node,&entry.identifiers);
            if (identifiers != SULFUR_STATUS_SUCCESS) {
                free(entry.device);
                destroy_stream_identifiers(&entry.identifiers);
                return identifiers;
            }
        }
    } else if (destination) {
        const char *mode = audio_string(conversion,node,"channelCountMode","MAX");
        entry.channel_mode = strcmp(mode,"EXPLICIT") == 0 ? SULFUR_AUDIO_CHANNELS_EXPLICIT :
            strcmp(mode,"CLAMPED_MAX") == 0 ? SULFUR_AUDIO_CHANNELS_CLAMPED_MAX : SULFUR_AUDIO_CHANNELS_MAX;
        if (!token_in("EXPLICIT CLAMPED_MAX MAX",mode))
            return invalid_field(conversion,node,"channelCountMode","Unknown audio channel count mode");
        const char *interpretation = audio_string(conversion,node,"channelInterpretation","SPEAKERS");
        if (strcmp(interpretation,"DISCRETE") == 0)
            unsupported(conversion,node,"channelInterpretation","The host renderer uses speaker channel routing");
        else if (strcmp(interpretation,"SPEAKERS") != 0)
            return invalid_field(conversion,node,"channelInterpretation","Unknown audio channel interpretation");
        const sulfur_x3d_field *maximum = sulfur_x3d_find_field(conversion->document,node->id,"maxChannelCount");
        if (maximum != NULL && maximum->value.integers[0] < 0)
            return invalid_field(conversion,node,"maxChannelCount","Audio channel count must be nonnegative");
        entry.max_channels = maximum != NULL ? (uint32_t)maximum->value.integers[0] : 2;
        entry.device = strdup(audio_string(conversion,node,"mediaDeviceID",""));
        if (entry.device == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    } else {
        const sulfur_vec3f location = document_vector(conversion,node,"location",(sulfur_vec3f){0});
        const sulfur_vec3f direction = document_vector(conversion,node,"direction",(sulfur_vec3f){0,0,1});
        emitter->location = (sulfur_vec3d){location.x,location.y,location.z};
        emitter->direction = (sulfur_vec3d){direction.x,direction.y,direction.z};
        if (!(sulfur_vec3d_length_sq(emitter->direction) > 0)) emitter->direction = (sulfur_vec3d){0,0,1};
        emitter->spatialize = document_boolean(conversion,node,"spatialize");
        if (advanced) {
            const char *model_name = audio_string(conversion,node,"distanceModel","INVERSE");
            const sulfur_x3d_field *inner = sulfur_x3d_find_field(conversion->document,node->id,"coneInnerAngle");
            const sulfur_x3d_field *outer = sulfur_x3d_find_field(conversion->document,node->id,"coneOuterAngle");
            const double full = 2.0 * SULFUR_MATH_PI_F64;
            emitter->profile = (sulfur_audio_spatial_profile){
                .distance_model = strcmp(model_name,"LINEAR") == 0 ? SULFUR_AUDIO_DISTANCE_LINEAR :
                    strcmp(model_name,"EXPONENTIAL") == 0 ? SULFUR_AUDIO_DISTANCE_EXPONENTIAL : SULFUR_AUDIO_DISTANCE_INVERSE,
                .rolloff = document_number(conversion,node,"rolloffFactor",1),
                .cone_inner_angle = inner == NULL ? full : fmin(full,inner->value.numbers[0]),
                .cone_outer_angle = outer == NULL ? full : fmin(full,outer->value.numbers[0]),
                .cone_outer_gain = document_number(conversion,node,"coneOuterGain",0),
            };
            if (!token_in("LINEAR EXPONENTIAL INVERSE",model_name))
                return invalid_field(conversion,node,"distanceModel","Unknown audio distance model");
            if (!sulfur_audio_spatial_profile_valid(&emitter->profile) ||
                (inner != NULL && inner->value.numbers[0] > full + 0.00002) ||
                (outer != NULL && outer->value.numbers[0] > full + 0.00002))
                return invalid_field(conversion,node,"coneOuterAngle","Invalid cone angles, outer gain, or rolloff");
            emitter->min_front = emitter->min_back = document_number(conversion,node,"referenceDistance",1);
            emitter->max_front = emitter->max_back = document_number(conversion,node,"maxDistance",10000);
            if (!(emitter->min_front >= 0 && emitter->max_front >= emitter->min_front && isfinite(emitter->max_front)))
                return invalid_field(conversion,node,"maxDistance","Maximum distance must be finite and at least the reference distance");
            entry.hrtf = audio_flag(conversion,node,"enableHRTF");
            entry.doppler = audio_flag(conversion,node,"dopplerEnabled");
        } else {
            emitter->min_front = document_number(conversion,node,"minFront",1);
            emitter->min_back = document_number(conversion,node,"minBack",1);
            emitter->max_front = document_number(conversion,node,"maxFront",10);
            emitter->max_back = document_number(conversion,node,"maxBack",10);
            if (!(emitter->min_front >= 0 && emitter->min_back >= 0 && emitter->max_front >= emitter->min_front &&
                emitter->max_back >= emitter->min_back)) {
                conversion_warning(conversion,node,"maxFront","Sound ranges need 0 <= minimum <= maximum",SULFUR_X3D_DIAGNOSTIC_FIELD, true);
                emitter->min_front = fmax(0,emitter->min_front);
                emitter->min_back = fmax(0,emitter->min_back);
                emitter->max_front = fmax(emitter->min_front,emitter->max_front);
                emitter->max_back = fmax(emitter->min_back,emitter->max_back);
            }
        }
    }
    uint32_t group;
    sulfur_status status = sulfur_scene_add_definition(model->scene,definition,&group);
    if (status == SULFUR_STATUS_SUCCESS) *out = group;
    uint32_t outputs[SULFUR_AUDIO_MAX_CHANNELS], feedback[SULFUR_AUDIO_MAX_CHANNELS];
    unsigned inputs = 0, output_count = 0, feedback_count = 0;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(conversion->document,node->first_child);
        child != NULL && status == SULFUR_STATUS_SUCCESS; child = sulfur_x3d_get_node(conversion->document,child->next_sibling)) {
        if (metadata_node(child)) continue;
        const bool output = child->container_field != NULL && strcmp(child->container_field,"outputs") == 0;
        uint32_t input = UINT32_MAX;
        if (output && (processor != SULFUR_AUDIO_NODE_CHANNEL_SPLITTER || audio_processor_kind(child->type) == 0)) {
            unsupported(conversion,child,"containerField","A splitter output must target a supported audio processing or channel node");
        } else if (!output && audio_source_node(child->type) && (x3d_version_four(conversion) || inputs == 0)) {
            uint32_t clip;
            status = audio_clip_definition(conversion,child,&clip);
            if (status == SULFUR_STATUS_SUCCESS && clip != UINT32_MAX) input = model->audio_clips[clip].definition;
        } else if (audio_processor_kind(child->type) != 0 ||
            (destination && token_in("Sound SpatialSound",child->type))) {
            status = spatial_definition(conversion,child,output ? "outputs" : "children",depth+1,&input);
        } else {
            unsupported(conversion,child,NULL,"Unsupported sound graph input");
        }
        if (status == SULFUR_STATUS_SUCCESS && input != UINT32_MAX) {
            if ((output && output_count == SULFUR_AUDIO_MAX_CHANNELS) ||
                (processor == SULFUR_AUDIO_NODE_CHANNEL_MERGER && inputs == SULFUR_AUDIO_MAX_CHANNELS)) {
                status = invalid_field(conversion,child,"containerField","Too many Audio graph channels");
                break;
            }
            bool back_edge = false;
            if (child->use != NULL && !output && processor != 0 && audio_processor_kind(child->type) != 0) {
                for (const sulfur_x3d_node *parent = node; parent != NULL && !back_edge;
                    parent = sulfur_x3d_get_node(conversion->document,parent->parent)) {
                    back_edge = parent->id == child->use_target;
                }
            }
            if (back_edge) {
                if (feedback_count == SULFUR_AUDIO_MAX_CHANNELS)
                    status = invalid_field(conversion,child,"USE","Too many audio feedback inputs");
                else feedback[feedback_count++] = input;
            } else {
                uint32_t edge;
                status = sulfur_scene_add_definition_child(model->scene,group,input,&edge);
            }
            if (output) outputs[output_count++] = input;
            else ++inputs;
        }
    }
    entry.processor.input_count = inputs;
    if (status == SULFUR_STATUS_SUCCESS && output_count != 0) {
        entry.processor.outputs = malloc(output_count * sizeof(*outputs));
        if (entry.processor.outputs == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
        else {
            memcpy(entry.processor.outputs,outputs,output_count * sizeof(*outputs));
            entry.processor.output_count = output_count;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && feedback_count != 0) {
        entry.processor.feedback_inputs = malloc(feedback_count*sizeof(*feedback));
        if (entry.processor.feedback_inputs == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
        else {
            memcpy(entry.processor.feedback_inputs,feedback,feedback_count*sizeof(*feedback));
            entry.processor.feedback_count = feedback_count;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && model->sound_count == model->sound_capacity) {
        const uint32_t capacity = model->sound_capacity == 0 ? 4 : model->sound_capacity * 2;
        struct x3d_sound *sounds = realloc(model->sounds,capacity * sizeof(*sounds));
        if (sounds == NULL) {
            free(entry.device);
            free(entry.processor.outputs);
            free(entry.processor.feedback_inputs);
            free(entry.processor.samples);
            destroy_stream_identifiers(&entry.identifiers);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        model->sounds = sounds;
        model->sound_capacity = capacity;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        entry.definition = group;
        model->sounds[model->sound_count++] = entry;
        *out = group;
    } else {
        free(entry.device);
        free(entry.processor.outputs);
        free(entry.processor.feedback_inputs);
        free(entry.processor.samples);
        destroy_stream_identifiers(&entry.identifiers);
    }
    return status;
}

static sulfur_status spatial_definition(struct conversion *conversion, const sulfur_x3d_node *source,
    const char *container, uint32_t depth, uint32_t *out)
{
    *out = UINT32_MAX;
    if (token_in("ROUTE IMPORT EXPORT ProtoDeclare ExternProtoDeclare NurbsSet HAnimMotion",source->type) || x3d_interpolator_type(source->type) != NULL ||
        event_utility(source->type) || metadata_node(source)) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (strcmp(source->type, "WorldInfo") == 0) {
        const sulfur_x3d_node *node = resolved_node(conversion, source, "children", true);
        if (node != NULL && source->use == NULL) {
            inspect_fields(conversion, node, "title info");
            inspect_children(conversion, node);
        }
        return SULFUR_STATUS_SUCCESS;
    }
    const bool direct = container != NULL && strcmp(container,"skin") == 0 && explicit_geometry(source->type) != NULL;
    const bool shape = direct || strcmp(source->type, "Shape") == 0;
    const bool anchor = strcmp(source->type,"Anchor") == 0;
    const bool humanoid = strcmp(source->type,"HAnimHumanoid") == 0;
    const bool joint = strcmp(source->type,"HAnimJoint") == 0;
    const bool segment = strcmp(source->type,"HAnimSegment") == 0;
    const bool hanim = segment || hanim_transform(source->type);
    const bool transform = strcmp(source->type, "Transform") == 0 || (hanim && !segment);
    const bool collision = strcmp(source->type, "Collision") == 0;
    const bool lod = strcmp(source->type, "LOD") == 0;
    const bool billboard = strcmp(source->type,"Billboard") == 0;
    const bool navigation = strcmp(source->type,"NavigationInfo") == 0;
    const bool textured_background = strcmp(source->type,"TextureBackground") == 0;
    const bool background = textured_background || strcmp(source->type,"Background") == 0;
    const bool time_sensor = strcmp(source->type,"TimeSensor") == 0;
    const enum x3d_sensor_kind sensor = x3d_sensor_kind(source->type);
    const bool sound = audio_group_node(source->type);
    const bool audio_source = audio_source_node(source->type);
    const bool local_fog = strcmp(source->type,"LocalFog") == 0;
    const bool fog = local_fog || strcmp(source->type,"Fog") == 0;
    const bool viewpoint_group = strcmp(source->type, "ViewpointGroup") == 0;
    const bool switch_node = strcmp(source->type,"Switch") == 0;
    const bool group = strcmp(source->type, "Group") == 0 || collision || lod || billboard || viewpoint_group || switch_node || anchor || segment;
    const bool viewpoint = strcmp(source->type, "Viewpoint") == 0 || strcmp(source->type, "OrthoViewpoint") == 0;
    const bool inline_node = strcmp(source->type, "Inline") == 0;
    const sulfur_light_type light_type = authored_light_type(source);
    const bool authored_light = light_type != SULFUR_LIGHT_UNSUPPORTED;
    if (!shape && !transform && !group && !viewpoint && !authored_light && !inline_node && !navigation && !background && !fog && !time_sensor && !sound && !audio_source && sensor == SENSOR_NONE) {
        unsupported(conversion, source, NULL, "Unsupported grouping child");
        return SULFUR_STATUS_SUCCESS;
    }
    if (audio_source) {
        uint32_t clip;
        const sulfur_status status = audio_clip_definition(conversion,source,&clip);
        if (status == SULFUR_STATUS_SUCCESS && clip != UINT32_MAX) *out = conversion->model->audio_clips[clip].definition;
        return status;
    }
    if (sound && strcmp(source->type,"Sound") != 0 && !x3d_version_four(conversion)) {
        unsupported(conversion,source,NULL,"This audio node requires X3D 4.0");
        return SULFUR_STATUS_SUCCESS;
    }
    const bool proxy = source->container_field != NULL && strcmp(source->container_field,"proxy") == 0;
    const bool dedicated_navigation = navigation && source->container_field != NULL &&
        strcmp(source->container_field,"navigationInfo") == 0;
    const sulfur_x3d_node *node = resolved_node(conversion,source,container != NULL ? container : proxy ? "proxy" :
        dedicated_navigation ? "navigationInfo" : "children",true);
    if (node == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_x3d_binding *binding = &conversion->model->bindings[node->id].published;
    if (binding->definition != UINT32_MAX) {
        *out = binding->definition;
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_status active = composition_status(conversion->composition);
    if (active != SULFUR_STATUS_SUCCESS) {
        return active;
    }
    if (depth > X3D_SCENE_DEPTH) {
        conversion_diagnostic(conversion->diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, source, NULL,
            "Scene depth limit exceeded");
        return SULFUR_STATUS_INVALID_RANGE;
    }

    if (viewpoint) {
        const sulfur_status status = viewpoint_from_document(conversion, node, &binding->definition);
        if (status == SULFUR_STATUS_SUCCESS) {
            *out = binding->definition;
        }
        return status;
    }
    sulfur_scene_node definition = sulfur_scene_node_default();
    if (switch_node) {
        const sulfur_x3d_field *choice = sulfur_x3d_find_field(conversion->document,node->id,"whichChoice");
        definition.switch_node = true;
        definition.switch_choice = choice != NULL ? choice->value.integers[0] : -1;
    }
    definition.id = node->id;
    definition.name = node->def != NULL ? node->def : node->type;
    definition.joint = joint;
    if (hanim) {
        const sulfur_x3d_field *name = sulfur_x3d_find_field(conversion->document,node->id,"name");
        if (name != NULL && name->value.strings[0][0] != '\0') {
            definition.name = name->value.strings[0];
        }
        const sulfur_x3d_field *display = sulfur_x3d_find_field(conversion->document,node->id,"bboxDisplay");
        if (display != NULL && display->value.boolean) {
            unsupported(conversion,node,"bboxDisplay","Bounding box visualization is unavailable");
        }
        if (humanoid) {
            const sulfur_x3d_field *loa = sulfur_x3d_find_field(conversion->document,node->id,"loa");
            if (loa != NULL && (loa->value.integers[0] < -1 || loa->value.integers[0] > 4)) {
                return invalid_field(conversion,node,"loa","Level of articulation must be between -1 and 4");
            }
        }
    }
    sulfur_scene *scene = conversion->model->scene;
    if (authored_light) {
        const bool four = x3d_version_four(conversion);
        const bool directional = light_type == SULFUR_LIGHT_DIRECTIONAL;
        const bool spot = light_type == SULFUR_LIGHT_SPOT;
        const sulfur_x3d_field *global = sulfur_x3d_find_field(conversion->document, node->id, "global");
        const sulfur_x3d_field *shadows = sulfur_x3d_find_field(conversion->document, node->id, "shadows");
        const sulfur_x3d_field *shadow_intensity = sulfur_x3d_find_field(conversion->document, node->id, "shadowIntensity");
        if (global != NULL && strcmp(sulfur_x3d_get_info(conversion->document)->version, "3.0") == 0) {
            return invalid_field(conversion, node, "global", "Light global scope requires X3D 3.1 or newer");
        }
        if (!four && (shadows != NULL || shadow_intensity != NULL)) {
            return invalid_field(conversion, node, shadows != NULL ? "shadows" : "shadowIntensity",
                "Authored light shadows require X3D 4.0");
        }
        inspect_fields(conversion, node, directional ?
            "ambientIntensity color global intensity on shadows shadowIntensity direction" : spot ?
            "ambientIntensity color global intensity on shadows shadowIntensity location radius attenuation direction beamWidth cutOffAngle" :
            "ambientIntensity color global intensity on shadows shadowIntensity location radius attenuation");
        inspect_children(conversion, node);
        sulfur_scene_light light = sulfur_scene_light_default(light_type);
        light.name = definition.name;
        light.color = document_vector(conversion, node, "color", light.color);
        light.enabled = document_boolean(conversion, node, "on");
        light.scope = (global != NULL ? global->value.boolean : !directional)
            ? SULFUR_SCENE_LIGHT_GLOBAL : SULFUR_SCENE_LIGHT_PARENT_SUBTREE;
        light.intensity = document_number(conversion, node, "intensity", 1);
        light.profile.color_encoding = SULFUR_COLOR_LINEAR;
        light.profile.ambient_mode = SULFUR_LIGHT_AMBIENT_INDEPENDENT;
        light.profile.ambient = document_number(conversion, node, "ambientIntensity", 0);
        if (four) {
            light.profile.physical_material_unit = directional ? SULFUR_LIGHT_INTENSITY_LUX : SULFUR_LIGHT_INTENSITY_CANDELA;
        }
        if (light.intensity < 0 || (!four && light.intensity > 1)) {
            return invalid_field(conversion, node, "intensity", "Light intensity exceeds the document version's range");
        }
        if (light.profile.ambient < 0 || light.profile.ambient > 1) {
            return invalid_field(conversion, node, "ambientIntensity", "Ambient intensity must be between zero and one");
        }
        light.shadow.requested = shadows != NULL && shadows->value.boolean;
        light.shadow.intensity = document_number(conversion, node, "shadowIntensity", 1);
        light.shadow.update = SULFUR_SHADOW_WHEN_INVALIDATED;
        light.shadow.resolution = 256;
        light.shadow.depth_bias = .001f;
        if (light.shadow.intensity < 0 || light.shadow.intensity > 1) {
            return invalid_field(conversion, node, "shadowIntensity", "Shadow intensity must be between zero and one");
        }
        if (directional || spot) {
            const sulfur_vec3f direction = document_vector(conversion, node, "direction", light.direction);
            sulfur_vec3d normalized;
            if (sulfur_vec3d_normalize((sulfur_vec3d){direction.x,direction.y,direction.z}, &normalized) != SULFUR_STATUS_SUCCESS) {
                if (!conversion->composition->config->recover_malformed_assets) {
                    return invalid_field(conversion, node, "direction", "Light direction must be nonzero");
                }
                normalized = (sulfur_vec3d){0,0,-1};
                conversion_warning(conversion,node,"direction", "Used the default direction for a zero-length light direction",
                SULFUR_X3D_DIAGNOSTIC_FIELD, true);
            }
            light.direction = (sulfur_vec3f){(float)normalized.x,(float)normalized.y,(float)normalized.z};
        }
        if (!directional) {
            const sulfur_x3d_field *location = sulfur_x3d_find_field(conversion->document, node->id, "location");
            if (location != NULL) {
                const double *xyz = location->value.numbers;
                light.position = (sulfur_vec3d){xyz[0],xyz[1],xyz[2]};
            }
            light.range = document_number(conversion, node, "radius", 100);
            light.range_limited = true;
            light.attenuation_unit_meters = conversion->length_unit;
            light.profile.attenuation = SULFUR_LIGHT_POLYNOMIAL;
            light.profile.coefficients = document_vector(conversion, node, "attenuation", (sulfur_vec3f){1,0,0});
            if (light.range < 0) {
                return invalid_field(conversion, node, "radius", "Light radius must be nonnegative");
            }
            if (!sulfur_appearance_color_valid(light.profile.coefficients)) {
                return invalid_field(conversion, node, "attenuation", "Attenuation coefficients must be nonnegative");
            }
        }
        if (spot) {
            const sulfur_x3d_field *beam = sulfur_x3d_find_field(conversion->document, node->id, "beamWidth");
            const sulfur_x3d_field *cutoff = sulfur_x3d_find_field(conversion->document, node->id, "cutOffAngle");
            const double half_pi = SULFUR_MATH_PI_F64 * .5;
            const double inner = beam != NULL ? beam->value.numbers[0] * conversion->angle_unit :
                SULFUR_MATH_PI_F64 * (four ? 3.0 / 16.0 : .25);
            const double outer = cutoff != NULL ? cutoff->value.numbers[0] * conversion->angle_unit : half_pi;
            if ((float)inner <= 0 || inner > (double)(float)half_pi) {
                return invalid_field(conversion, node, "beamWidth", "Beam width must be greater than zero and at most pi/2 radians");
            }
            if ((float)outer <= 0 || outer > (double)(float)half_pi) {
                return invalid_field(conversion, node, "cutOffAngle", "Cutoff angle must be greater than zero and at most pi/2 radians");
            }
            light.inner_cone = (float)fmin(inner, outer);
            light.outer_cone = (float)outer;
            light.profile.falloff = SULFUR_SPOT_LINEAR_ANGLE;
        }
        sulfur_status status = sulfur_scene_add_light(scene, &light, &definition.light);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_add_definition(scene, &definition, &binding->definition);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            binding->light = definition.light;
            *out = binding->definition;
        }
        return status;
    }
    if (sensor != SENSOR_NONE && sensor != SENSOR_COLLISION) {
        inspect_fields(conversion,node,"enabled description autoOffset axisRotation minPosition maxPosition offset "
            "diskAngle minAngle maxAngle deletionAllowed center size targetObject");
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(conversion->document,node->first_child); child != NULL;
            child = sulfur_x3d_get_node(conversion->document,child->next_sibling)) {
            if (strncmp(child->type,"Metadata",8) == 0) continue;
            if (sensor == SENSOR_TRANSFORM && child->container_field != NULL &&
                strcmp(child->container_field,"targetObject") == 0) continue;
            unsupported(conversion,child,NULL,"Unsupported sensor child");
        }
        const sulfur_status status = sulfur_scene_add_definition(scene,&definition,&binding->definition);
        if (status == SULFUR_STATUS_SUCCESS) *out = binding->definition;
        return status;
    }
    if (sound) {
        const sulfur_status status = sound_definition(conversion,node,&definition,depth,&binding->definition);
        if (status == SULFUR_STATUS_SUCCESS) *out = binding->definition;
        return status;
    }
    if (time_sensor) {
        inspect_fields(conversion,node,"cycleInterval enabled loop startTime stopTime pauseTime resumeTime description");
        const char *const names[] = {"cycleInterval","startTime","stopTime","pauseTime","resumeTime"};
        sulfur_time_sensor_inputs inputs = {.cycle_interval = 1,.enabled = document_boolean(conversion,node,"enabled")};
        double *values[] = {&inputs.cycle_interval,&inputs.start_time,&inputs.stop_time,&inputs.pause_time,&inputs.resume_time};
        for (unsigned i = 0; i < sizeof(names)/sizeof(names[0]); ++i) {
            const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document,node->id,names[i]);
            if (field != NULL) *values[i] = field->value.numbers[0];
        }
        if (!(inputs.cycle_interval > 0)) return invalid_field(conversion,node,"cycleInterval","Cycle interval must be positive");
        const sulfur_x3d_field *loop = sulfur_x3d_find_field(conversion->document,node->id,"loop");
        inputs.loop = loop != NULL && loop->value.boolean;
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(conversion->document,node->first_child); child != NULL;
            child = sulfur_x3d_get_node(conversion->document,child->next_sibling)) {
            if (strncmp(child->type,"Metadata",8) != 0) unsupported(conversion,child,NULL,"Unsupported TimeSensor child");
        }
        definition.time_sensor = &inputs;
        const sulfur_x3d_field *description = sulfur_x3d_find_field(conversion->document,node->id,"description");
        definition.time_sensor_description = description != NULL ? description->value.strings[0] : "";
        const sulfur_status status = sulfur_scene_add_definition(scene,&definition,&binding->definition);
        if (status == SULFUR_STATUS_SUCCESS) *out = binding->definition;
        return status;
    }
    if (navigation || background || fog) {
        sulfur_status status;
        if (navigation) {
            definition.has_navigation = true;
            status = navigation_from_document(conversion,node,&definition.navigation);
        } else if (background) {
            status = background_from_document(conversion,node,textured_background,&definition.background);
            if (status == SULFUR_STATUS_SUCCESS && textured_background)
                definition.background_texture_bindings = conversion->model->bindings[node->id].background->textures;
        } else {
            definition.has_fog = true;
            definition.local_fog = local_fog;
            status = fog_from_document(conversion,node,local_fog,&definition.fog);
        }
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_add_definition(scene,&definition,&binding->definition);
        if (status == SULFUR_STATUS_SUCCESS) *out = binding->definition;
        return status;
    }
    definition.visible = document_boolean(conversion, node, "visible");
    definition.billboard = billboard;
    definition.billboard_axis = document_vector(conversion,node,"axisOfRotation",(sulfur_vec3f){0,1,0});
    definition.lod = lod;
    if (lod) {
        definition.lod_center = document_vector(conversion,node,"center",(sulfur_vec3f){0});
        const sulfur_x3d_field *force = sulfur_x3d_find_field(conversion->document,node->id,"forceTransitions");
        definition.force_lod_transitions = force != NULL && force->value.boolean;
        const sulfur_x3d_field *range = sulfur_x3d_find_field(conversion->document,node->id,"range");
        if (range != NULL) {
            for (uint32_t i = 0; i < range->count; ++i) {
                if (!(range->value.numbers[i] > (i == 0 ? 0 : range->value.numbers[i-1]))) {
                    return invalid_field(conversion,node,"range","LOD ranges must be positive and increasing");
                }
            }
            definition.lod_ranges = range->value.numbers;
            definition.lod_range_count = range->count;
        }
    }
    definition.collision_disabled = collision && !document_boolean(conversion,node,"enabled");
    if (collision) {
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(conversion->document,node->first_child);
            child != NULL; child = sulfur_x3d_get_node(conversion->document,child->next_sibling)) {
            if (child->container_field != NULL && strcmp(child->container_field,"proxy") == 0) definition.collision_has_proxy = true;
        }
    }
    if (viewpoint_group) {
        definition.viewpoint_group = true;
        definition.group_displayed = document_boolean(conversion,node,"displayed");
        definition.group_center = document_vector(conversion,node,"center",(sulfur_vec3f){0});
        definition.group_size = document_vector(conversion,node,"size",(sulfur_vec3f){0});
        if (definition.group_size.x < 0 || definition.group_size.y < 0 || definition.group_size.z < 0) {
            return invalid_field(conversion,node,"size","Viewpoint group sizes must be nonnegative");
        }
        const sulfur_x3d_field *retain = sulfur_x3d_find_field(conversion->document,node->id,"retainUserOffsets");
        const sulfur_x3d_field *description = sulfur_x3d_find_field(conversion->document,node->id,"description");
        definition.group_retain_camera_offset = retain != NULL && retain->value.boolean;
        if (description != NULL && description->value.strings[0][0] != 0) definition.name = description->value.strings[0];
    }
    if (shape && sulfur_x3d_find_field(conversion->document, node->id, "castShadow") != NULL) {
        if (!x3d_version_four(conversion)) {
            return invalid_field(conversion, node, "castShadow", "Shape.castShadow requires X3D 4.0");
        }
        definition.exclude_from_shadows = !document_boolean(conversion, node, "castShadow");
    }
    sulfur_status status = bounds_hint(conversion, node, binding);
    if (status == SULFUR_STATUS_SUCCESS && transform) {
        status = spatial_transform(conversion, node, &definition);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_add_definition(scene, &definition, &binding->definition);
    }
    if (status == SULFUR_STATUS_SUCCESS && inline_node) {
        const bool four = x3d_version_four(conversion);
        inspect_fields(conversion, node, four ? "bboxCenter bboxSize bboxDisplay visible url load description global "
            "autoRefresh autoRefreshTimeLimit" : "bboxCenter bboxSize url load");
        inspect_children(conversion, node);
        if (!four) {
            definition.visible = true;
        } else {
            const sulfur_x3d_field *global = sulfur_x3d_find_field(conversion->document, node->id, "global");
            definition.contain_lights = global == NULL || !global->value.boolean;
            const sulfur_x3d_field *display = sulfur_x3d_find_field(conversion->document, node->id, "bboxDisplay");
            if (display != NULL && display->value.boolean) {
                unsupported(conversion, node, "bboxDisplay", "Bounding box visualization is unavailable");
            }
            const sulfur_x3d_field *refresh = sulfur_x3d_find_field(conversion->document, node->id, "autoRefresh");
            const sulfur_x3d_field *refresh_limit =
                sulfur_x3d_find_field(conversion->document, node->id, "autoRefreshTimeLimit");
            if (refresh != NULL && refresh->value.numbers[0] < 0) {
                return invalid_field(conversion, node, "autoRefresh", "Refresh interval must be nonnegative");
            }
            if (refresh_limit != NULL && refresh_limit->value.numbers[0] < 0) {
                return invalid_field(conversion, node, "autoRefreshTimeLimit", "Refresh time limit must be nonnegative");
            }
        }
        conversion->model->bindings[node->id].inline_node = true;
        ++conversion->model->inline_count;
        status = sulfur_scene_set_definition(scene, binding->definition, &definition);
    } else if (status == SULFUR_STATUS_SUCCESS && shape) {
        status = shape_resources(conversion, node,direct);
    } else if (status == SULFUR_STATUS_SUCCESS) {
        inspect_fields(conversion, node, humanoid ? "bboxCenter bboxSize bboxDisplay visible center rotation scale scaleOrientation translation name description info loa skeletalConfiguration version jointBindingPositions jointBindingRotations jointBindingScales motionsEnabled" :
            joint ? "bboxCenter bboxSize bboxDisplay visible center rotation scale scaleOrientation translation name description limitOrientation llimit ulimit stiffness skinCoordIndex skinCoordWeight" :
            segment ? "bboxCenter bboxSize bboxDisplay visible name description centerOfMass mass momentsOfInertia" :
            hanim ? "bboxCenter bboxSize bboxDisplay visible center rotation scale scaleOrientation translation name description" :
            transform ? "bboxCenter bboxSize visible center rotation scale scaleOrientation translation" :
            switch_node ? "bboxCenter bboxSize visible whichChoice" :
            collision ? "bboxCenter bboxSize visible enabled" :
            lod ? "bboxCenter bboxSize visible center range forceTransitions" :
            billboard ? "bboxCenter bboxSize visible axisOfRotation" :
            anchor ? "bboxCenter bboxSize visible url description parameter" :
            viewpoint_group ? "center size description displayed retainUserOffsets" : "bboxCenter bboxSize visible");
        const sulfur_x3d_document *document = conversion->document;
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document, node->first_child);
             child != NULL && status == SULFUR_STATUS_SUCCESS; child = sulfur_x3d_get_node(document, child->next_sibling)) {
            if (metadata_node(child)) {
                continue;
            }
            const char *child_container = NULL;
            if (humanoid) {
                const char *field = child->container_field != NULL ? child->container_field : "";
                if (token_in("joints segments sites",field)) {
                    const char *type = strcmp(field,"joints") == 0 ? "HAnimJoint" :
                        strcmp(field,"segments") == 0 ? "HAnimSegment" : "HAnimSite";
                    if (strcmp(child->type,type) != 0 || child->use == NULL) {
                        conversion_warning(conversion,child,"containerField", "HAnim reference collections require a USE of the matching node type",
                SULFUR_X3D_DIAGNOSTIC_STRUCTURE, false);
                    }
                    continue;
                }
                if (token_in("skinCoord skinNormal skinBindingCoords skinBindingNormals",field) ||
                    (strcmp(field,"motions") == 0 && strcmp(child->type,"HAnimMotion") == 0)) {
                    continue;
                }
                if ((strcmp(field,"skeleton") != 0 || !token_in("HAnimJoint HAnimSite",child->type)) &&
                    (strcmp(field,"viewpoints") != 0 || strcmp(child->type,"HAnimSite") != 0) && strcmp(field,"skin") != 0) {
                    unsupported(conversion,child,"containerField","Unsupported HAnimHumanoid child");
                    continue;
                }
                child_container = field;
            } else if ((joint || segment) && strcmp(child->type,"HAnimDisplacer") == 0 && child->container_field != NULL &&
                strcmp(child->container_field,"displacers") == 0) {
                continue;
            } else if (joint && !token_in("HAnimJoint HAnimSegment",child->type) &&
                !(strcmp(child->type,"HAnimSite") == 0 && strcmp(sulfur_x3d_get_info(document)->version,"4.1") == 0)) {
                conversion_warning(conversion,child,"containerField", "HAnimJoint children must be joints or segments",
                SULFUR_X3D_DIAGNOSTIC_STRUCTURE, false);
                continue;
            } else if (segment && child->container_field != NULL && strcmp(child->container_field,"coord") == 0 &&
                token_in("Coordinate CoordinateDouble",child->type)) {
                continue;
            }
            if (viewpoint_group && strcmp(child->type,"ViewpointGroup") != 0 && strcmp(child->type,"Viewpoint") != 0 &&
                strcmp(child->type,"OrthoViewpoint") != 0) {
                conversion_warning(conversion,child,NULL, "ViewpointGroup accepts only viewpoints and viewpoint groups",
                SULFUR_X3D_DIAGNOSTIC_STRUCTURE, false);
                continue;
            }
            uint32_t child_definition, edge;
            status = spatial_definition(conversion, child, child_container, depth + 1, &child_definition);
            if (status == SULFUR_STATUS_SUCCESS && child_definition != UINT32_MAX) {
                if (collision && child->container_field != NULL && strcmp(child->container_field,"proxy") == 0) {
                    sulfur_scene_node wrapper = sulfur_scene_node_default();
                    wrapper.collision_proxy = true;
                    wrapper.id = UINT64_MAX - 2;
                    uint32_t proxy_definition;
                    status = sulfur_scene_add_definition(scene,&wrapper,&proxy_definition);
                    if (status == SULFUR_STATUS_SUCCESS) {
                        status = sulfur_scene_add_definition_child(scene,proxy_definition,child_definition,&edge);
                        child_definition = proxy_definition;
                    }
                }
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_scene_add_definition_child(scene, binding->definition, child_definition, &edge);
                }
                if (status == SULFUR_STATUS_INVALID_RANGE) {
                    conversion_diagnostic(conversion->diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, child, NULL,
                        "Shared hierarchy exceeds Scene depth or occurrence limits");
                }
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *out = binding->definition;
    }
    return status;
}

enum { X3D_HANIM_JOINT_LIMIT = 4096 };

struct x3d_hanim_joint {
    const sulfur_x3d_node *node;
    sulfur_skin_joint binding;
    sulfur_mat4d inverse_bind;
};

struct x3d_hanim_skin {
    struct x3d_hanim_joint *joints;
    uint32_t count, capacity;
    const sulfur_x3d_node *coordinate, *normal;
    const sulfur_x3d_field *bind_points, *bind_normals;
    const sulfur_x3d_field *joint_fields[3];
    uint32_t *joint_order;
    uint32_t joint_order_count;
    uint32_t point_count;
    uint32_t humanoid_definition;
    sulfur_skin_weights weights;
};

static bool hanim_container(const sulfur_x3d_node *node,const char *field)
{
    return node->container_field != NULL && strcmp(node->container_field,field) == 0;
}

static const sulfur_x3d_node *hanim_child(struct conversion *conversion,const sulfur_x3d_node *parent,
    const char *field,const char *types)
{
    const sulfur_x3d_document *document = conversion->document;
    for (const sulfur_x3d_node *node = sulfur_x3d_get_node(document,parent->first_child); node != NULL;
        node = sulfur_x3d_get_node(document,node->next_sibling)) {
        if (!hanim_container(node,field)) continue;
        if (!token_in(types,node->type)) {
            conversion_warning(conversion,node,"containerField", "Unexpected HAnim property node type",
                SULFUR_X3D_DIAGNOSTIC_STRUCTURE, false);
            continue;
        }
        return resolved_node(conversion,node,field,true);
    }
    return NULL;
}

static const double *hanim_binding_values(const sulfur_x3d_field *field,uint32_t slot,unsigned tuple)
{
    if (field == NULL || field->count == 0) return NULL;
    if (field->count == 1) return field->value.numbers;
    return slot < field->count ? field->value.numbers+(size_t)slot*tuple : NULL;
}

static sulfur_status hanim_joint_bindings(struct conversion *conversion,struct x3d_hanim_skin *skin,
    uint32_t definition,sulfur_mat4d parent)
{
    const sulfur_status active = composition_status(conversion->composition);
    if (active != SULFUR_STATUS_SUCCESS) return active;
    const sulfur_scene *scene = conversion->model->scene;
    const sulfur_scene_node *entry = sulfur_scene_get_definition(scene,definition);
    if (entry == NULL || !entry->joint) return SULFUR_STATUS_SUCCESS;
    const sulfur_x3d_node *joint = sulfur_x3d_get_node(conversion->document,(uint32_t)entry->id);
    if (joint == NULL || skin->count >= X3D_HANIM_JOINT_LIMIT) {
        return geometry_limit(conversion,joint,NULL,"HAnim skeleton exceeds the joint limit");
    }
    for (uint32_t i = 0; i < skin->count; ++i) {
        if (skin->joints[i].binding.node == definition) {
            return invalid_field(conversion,joint,NULL,"Skin joint appears at multiple positions in the same skeleton");
        }
    }
    uint32_t slot = UINT32_MAX;
    for (uint32_t i = 0; i < skin->joint_order_count; ++i) {
        if (skin->joint_order[i] == joint->id) {
            slot = i;
            break;
        }
    }
    const double *translation = hanim_binding_values(skin->joint_fields[0],slot,3);
    const double *rotation = hanim_binding_values(skin->joint_fields[1],slot,4);
    const double *scale = hanim_binding_values(skin->joint_fields[2],slot,3);
    sulfur_spatial_transform transform = {
        .translation = translation != NULL ? coordinate_value(translation) : (sulfur_vec3d){0},
        .center = transform_vector(conversion,joint,"center",(sulfur_vec3d){0}),
        .scale = scale != NULL ? coordinate_value(scale) : (sulfur_vec3d){1,1,1},
        .rotation = {0,0,0,1},
    };
    sulfur_status status = transform_rotation(conversion,joint,"scaleOrientation",&transform.scale_orientation);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (rotation != NULL && rotation[3] != 0 &&
        sulfur_quatd_from_axis_angle(coordinate_value(rotation),rotation[3]*conversion->angle_unit,&transform.rotation) != SULFUR_STATUS_SUCCESS) {
        return invalid_field(conversion,joint,"jointBindingRotations","A nonzero binding rotation requires a nonzero axis");
    }
    if (transform.scale.x <= 0 || transform.scale.y <= 0 || transform.scale.z <= 0) {
        return invalid_field(conversion,joint,"jointBindingScales","Joint binding scale components must be positive");
    }
    sulfur_mat4d local, bind, inverse;
    status = sulfur_transform_spatial_f64(&transform,&local);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    bind = sulfur_mat4d_mul(parent,local);
    status = sulfur_transform_inverse_f64(bind,&inverse);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    struct x3d_hanim_joint record = {.node = joint,.inverse_bind = inverse,.binding = {.node = definition}};
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_transform_relative_f32(bind,(sulfur_vec3d){0},&record.binding.bind_world);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_transform_relative_f32(inverse,(sulfur_vec3d){0},&record.binding.inverse_bind);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    void *grown = grow(skin->joints,skin->count,&skin->capacity,sizeof(*skin->joints));
    if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    skin->joints = grown;
    skin->joints[skin->count++] = record;
    uint32_t count;
    const uint32_t *children = sulfur_scene_get_definition_children(scene,definition,&count);
    for (uint32_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = hanim_joint_bindings(conversion,skin,children[i],bind);
    }
    return status;
}

static sulfur_status hanim_influences(struct conversion *conversion,struct x3d_hanim_skin *skin)
{
    if (skin->count == 0) return SULFUR_STATUS_SUCCESS;
    const sulfur_x3d_document *document = conversion->document;
    sulfur_skin_joint_weights *groups = calloc(skin->count,sizeof(*groups));
    if (groups == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    for (uint32_t j = 0; j < skin->count; ++j) {
        const sulfur_x3d_node *joint = skin->joints[j].node;
        const sulfur_x3d_field *index = sulfur_x3d_find_field(document,joint->id,"skinCoordIndex");
        const sulfur_x3d_field *weight = sulfur_x3d_find_field(document,joint->id,"skinCoordWeight");
        const size_t count = index != NULL ? index->count : 0;
        if (count != (weight != NULL ? weight->count : 0)) {
            if (weight == NULL || weight->count < count || !conversion->composition->config->recover_malformed_assets) {
                free(groups);
                return invalid_field(conversion,joint,"skinCoordWeight","Each skin coordinate index needs a matching weight");
            }
            conversion_warning(conversion,joint,"skinCoordWeight", "Ignored surplus skin weights without matching coordinate indices",
                SULFUR_X3D_DIAGNOSTIC_FIELD, true);
        }
        groups[j] = (sulfur_skin_joint_weights){index != NULL ? index->value.integers : NULL,
            weight != NULL ? weight->value.numbers : NULL,count};
    }
    uint32_t invalid;
    const sulfur_status status = sulfur_skin_weights_from_joints(groups,skin->count,skin->point_count,
        X3D_GEOMETRY_ITEMS,&skin->weights,&invalid);
    free(groups);
    if (invalid == UINT32_MAX) return status == SULFUR_STATUS_INVALID_RANGE ?
        geometry_limit(conversion,skin->joints[0].node,"skinCoordWeight","Skin influence limit exceeded") : status;
    const sulfur_x3d_node *joint = skin->joints[invalid].node;
    if (status == SULFUR_STATUS_INVALID_RANGE)
        return invalid_field(conversion,joint,"skinCoordIndex","Skin coordinate index exceeds the source coordinate array");
    return invalid_field(conversion,joint,"skinCoordWeight","Skin weights must be within [0, 1]");
}

static sulfur_status hanim_skin_mesh(struct conversion *conversion,const sulfur_x3d_node *node,
    const struct x3d_hanim_skin *skin,const sulfur_mesh_mappings *mapping,sulfur_mat4d geometry,
    struct x3d_deformation *deform)
{
    if (skin->count == 0) return SULFUR_STATUS_SUCCESS;
    const size_t joint_bytes = (size_t)skin->count*sizeof(*deform->joints);
    const size_t available = conversion->composition->config->composition.max_geometry_bytes -
        conversion->composition->geometry_bytes - conversion->model->geometry_bytes;
    sulfur_skin_weights weights;
    const sulfur_status remapped = joint_bytes <= available ?
        sulfur_skin_weights_remap(&skin->weights,mapping,X3D_GEOMETRY_ITEMS,available-joint_bytes,&weights) :
        SULFUR_STATUS_INVALID_RANGE;
    if (remapped == SULFUR_STATUS_INVALID_ARGUMENT)
        return invalid_field(conversion,node,"skinCoord","Skin mesh does not use the humanoid coordinate array");
    if (remapped == SULFUR_STATUS_INVALID_RANGE)
        return geometry_limit(conversion,node,"skinCoord","Generated skin exceeds the composition geometry limit");
    if (remapped != SULFUR_STATUS_SUCCESS) return remapped;
    deform->first_influence = weights.offsets;
    deform->influences = weights.influences;
    deform->joints = malloc(joint_bytes);
    if (deform->joints == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    for (uint32_t j = 0; j < skin->count; ++j) {
        deform->joints[j] = skin->joints[j].binding;
        const sulfur_mat4d map = sulfur_mat4d_mul(skin->joints[j].inverse_bind,geometry);
        const sulfur_status status = sulfur_transform_relative_f32(map,(sulfur_vec3d){0},&deform->joints[j].geometry_to_joint);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    deform->skin = (sulfur_scene_skin){.joints = deform->joints,.joint_count = skin->count,
        .first_influence = deform->first_influence,.influences = deform->influences,.influence_count = weights.influence_count,
        .joints_are_definitions = true,.relative_definitions = true,
        .skeleton_definition = skin->humanoid_definition,
        .binding_definition = conversion->model->bindings[node->id].published.definition};
    conversion->model->geometry_bytes += joint_bytes + ((size_t)weights.vertex_count+1U)*sizeof(*weights.offsets) +
        (size_t)weights.influence_count*sizeof(*weights.influences);
    return SULFUR_STATUS_SUCCESS;
}

struct x3d_hanim_displacer {
    const sulfur_x3d_node *node;
    uint32_t joint;
};

struct x3d_hanim_geometry {
    const struct x3d_hanim_skin *skin;
    const sulfur_x3d_node *coordinate;
    uint32_t point_count;
    struct x3d_hanim_displacer *displacers;
    uint32_t count, capacity, visits;
};

static sulfur_status hanim_collect_displacers(struct conversion *conversion,const sulfur_x3d_node *owner,
    uint32_t joint,struct x3d_hanim_geometry *geometry)
{
    const sulfur_x3d_document *document = conversion->document;
    for (const sulfur_x3d_node *node = sulfur_x3d_get_node(document,owner->first_child); node != NULL;
        node = sulfur_x3d_get_node(document,node->next_sibling)) {
        if (strcmp(node->type,"HAnimDisplacer") != 0 || !hanim_container(node,"displacers")) continue;
        const sulfur_x3d_node *source = resolved_node(conversion,node,"displacers",true);
        if (source == NULL) continue;
        if (geometry->count >= X3D_HANIM_JOINT_LIMIT) {
            return geometry_limit(conversion,source,"displacers","HAnim displacer limit exceeded");
        }
        void *grown = grow(geometry->displacers,geometry->count,&geometry->capacity,sizeof(*geometry->displacers));
        if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        geometry->displacers = grown;
        geometry->displacers[geometry->count++] = (struct x3d_hanim_displacer){source,joint};
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status hanim_morph_mesh(struct conversion *conversion,const struct x3d_hanim_geometry *source,
    const sulfur_mesh_mappings *mapping,sulfur_mat4d geometry,struct x3d_deformation *deform)
{
    const uint32_t count = source->count, vertices = mapping->vertex_count;
    if (count == 0) return SULFUR_STATUS_SUCCESS;
    const uint64_t bytes = (uint64_t)count *
        (sizeof(*deform->morphs)+sizeof(*deform->shapes)+sizeof(*deform->sources)+(uint64_t)vertices*sizeof(sulfur_vec3f));
    if (bytes > conversion->composition->config->composition.max_geometry_bytes - conversion->composition->geometry_bytes -
        conversion->model->geometry_bytes) {
        return geometry_limit(conversion,source->displacers[0].node,"displacers","Generated morph data exceeds the composition geometry limit");
    }
    deform->morphs = calloc(count,sizeof(*deform->morphs));
    deform->shapes = calloc(count,sizeof(*deform->shapes));
    deform->sources = calloc(count,sizeof(*deform->sources));
    if (deform->morphs == NULL || deform->shapes == NULL || deform->sources == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_mat4d inverse = sulfur_mat4d_identity();
    if (source->skin == NULL) {
        const sulfur_status status = sulfur_transform_inverse_f64(geometry,&inverse);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    deform->morph_to_geometry = inverse;
    deform->source_points = source->point_count;
    sulfur_vec3f *points = calloc(source->point_count,sizeof(*points));
    if (points == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const sulfur_x3d_document *document = conversion->document;
    for (uint32_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_x3d_node *node = source->displacers[i].node;
        const sulfur_x3d_field *index = sulfur_x3d_find_field(document,node->id,"coordIndex");
        const sulfur_x3d_field *delta = sulfur_x3d_find_field(document,node->id,"displacements");
        const sulfur_x3d_field *name = sulfur_x3d_find_field(document,node->id,"name");
        const size_t length = index != NULL ? index->count : 0;
        const float weight = document_number(conversion,node,"weight",0);
        if (!isfinite(weight) || (delta != NULL && delta->count != 0 && delta->count != length)) {
            status = invalid_field(conversion,node,"displacements","Displacers require finite weights and matching coordinate indices and offsets");
            break;
        }
        sulfur_vec3f *offsets = malloc((size_t)vertices*sizeof(*offsets));
        if (offsets == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
            break;
        }
        status = sulfur_mesh_map_sparse_offsets(mapping,source->point_count,
            index != NULL ? index->value.integers : NULL,length,
            delta != NULL ? delta->value.numbers : NULL,delta != NULL ? delta->count : 0,inverse,points,offsets);
        if (status != SULFUR_STATUS_SUCCESS) {
            free(offsets);
            const bool bad_index = status == SULFUR_STATUS_INVALID_RANGE;
            status = invalid_field(conversion,node,bad_index ? "coordIndex" : "displacements",
                bad_index ? "Displacer index exceeds the source coordinate array" :
                    "Displacer offsets exceed the mesh position range");
            break;
        }
        const char *label = name != NULL ? name->value.strings[0] : node->def;
        char *stored_name = label != NULL ? strdup(label) : NULL;
        if (label != NULL && stored_name == NULL) {
            free(offsets);
            status = SULFUR_STATUS_ALLOCATION_FAILED;
            break;
        }
        deform->shapes[i] = (sulfur_morph_shape){.weight = 1,.positions = offsets};
        deform->morphs[i] = (sulfur_scene_morph){.name = stored_name,.id = node->id,.shapes = &deform->shapes[i],
            .shape_count = 1,.default_weight = weight,.min_weight = -FLT_MAX,.max_weight = FLT_MAX,
            .joint_space = source->skin != NULL,.joint = source->displacers[i].joint};
        deform->sources[i] = node->id;
        ++deform->morph_count;
    }
    free(points);
    if (status == SULFUR_STATUS_SUCCESS) conversion->model->geometry_bytes += (size_t)bytes;
    return status;
}

static sulfur_status hanim_binding_geometry(struct conversion *conversion,const sulfur_x3d_node *node,
    const struct x3d_hanim_skin *skin,const sulfur_mesh_mappings *mapping,const struct x3d_mesh *mesh,
    struct x3d_deformation *deform,sulfur_mesh_asset *output)
{
    if (skin->bind_points == NULL && skin->bind_normals == NULL) return SULFUR_STATUS_SUCCESS;
    const uint32_t count = mapping->vertex_count;
    const size_t bytes = (size_t)count*sizeof(sulfur_vec3f)*((skin->bind_points != NULL)+(skin->bind_normals != NULL));
    if (bytes > conversion->composition->config->composition.max_geometry_bytes - conversion->composition->geometry_bytes -
        conversion->model->geometry_bytes) {
        return geometry_limit(conversion,node,"skinBindingCoords","Binding geometry exceeds the composition geometry limit");
    }
    for (unsigned normal = 0; normal < 2; ++normal) {
        const sulfur_x3d_field *field = normal ? skin->bind_normals : skin->bind_points;
        if (field == NULL) continue;
        sulfur_vec3f **buffer = normal ? &deform->normals : &deform->positions;
        const sulfur_vec3f *original = normal ? output->normals : output->positions;
        if (normal && original == NULL) continue;
        *buffer = malloc((size_t)count*sizeof(**buffer));
        if (*buffer == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        const sulfur_status status = sulfur_mesh_map_vertex_vectors_ex(mapping,field->value.numbers,field->count,
            normal ? SULFUR_MESH_VECTOR_NORMAL : SULFUR_MESH_VECTOR_POSITION,
            mesh->rebased ? mesh->origin : (sulfur_vec3d){0},normal ? original : NULL,*buffer,count);
        if (status != SULFUR_STATUS_SUCCESS)
            return invalid_field(conversion,node,field->name,"Binding geometry has an invalid source index or vector");
        if (normal) output->normals = *buffer;
        else output->positions = *buffer;
    }
    conversion->model->geometry_bytes += bytes;
    return sulfur_mesh_asset_recalculate_bounds(output);
}

static sulfur_status hanim_publish_geometry(struct conversion *conversion,struct x3d_hanim_geometry *source,
    uint32_t definition,sulfur_mat4d parent)
{
    const sulfur_status active = composition_status(conversion->composition);
    if (active != SULFUR_STATUS_SUCCESS) return active;
    if (source->visits++ >= X3D_SCENE_OCCURRENCES) return SULFUR_STATUS_INVALID_RANGE;
    sulfur_scene *scene = conversion->model->scene;
    const sulfur_scene_node *entry = sulfur_scene_get_definition(scene,definition);
    if (entry == NULL) return SULFUR_STATUS_SUCCESS;
    sulfur_mat4d local = sulfur_transform_widen_f32(entry->local);
    if (entry->placement.enabled) {
        local.m[3] += entry->placement.position.x;
        local.m[7] += entry->placement.position.y;
        local.m[11] += entry->placement.position.z;
    }
    const sulfur_mat4d world = sulfur_mat4d_mul(parent,local);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (entry->mesh != UINT32_MAX && entry->id < conversion->model->binding_count) {
        const sulfur_x3d_node *node = sulfur_x3d_get_node(conversion->document,(uint32_t)entry->id);
        struct x3d_binding *binding = &conversion->model->bindings[entry->id];
        struct x3d_mesh *mesh = binding->shape_geometry;
        if (mesh != NULL && mesh->explicit_mesh != NULL && source->coordinate != NULL && binding->published.coord == source->coordinate->id &&
            binding->deformation == NULL) {
            sulfur_mesh_mappings mapping;
            status = sulfur_mesh_get_mappings(mesh->explicit_mesh,&mapping);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            if (mapping.attribute_origins == NULL) return invalid_field(conversion,node,"coord","Deformed meshes require source coordinate identities");
            for (uint32_t i = 0; i < mapping.vertex_count; ++i) {
                if (mapping.attribute_origins[i].position >= source->point_count) {
                    return invalid_field(conversion,node,"coord","Deformed mesh contains an invalid source coordinate");
                }
            }
            struct x3d_deformation *deform = calloc(1,sizeof(*deform));
            if (deform == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            binding->deformation = deform;
            deform->source_mesh = mesh;
            sulfur_scene_mesh descriptor = scene_mesh_descriptor(mesh);
            const sulfur_mat4d geometry = sulfur_mat4d_mul(world,sulfur_transform_widen_f32(entry->geometry_to_node));
            if (source->skin != NULL) {
                status = hanim_binding_geometry(conversion,node,source->skin,&mapping,mesh,deform,&descriptor.geometry);
                if (status == SULFUR_STATUS_SUCCESS) status = hanim_skin_mesh(conversion,node,source->skin,&mapping,geometry,deform);
                if (deform->skin.joint_count != 0) descriptor.skin = &deform->skin;
            }
            if (status == SULFUR_STATUS_SUCCESS) status = hanim_morph_mesh(conversion,source,&mapping,geometry,deform);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            descriptor.morphs = deform->morphs;
            descriptor.morph_count = deform->morph_count;
            sulfur_scene_node updated = *entry;
            status = sulfur_scene_add_mesh(scene,&descriptor,&updated.mesh);
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_set_definition(scene,definition,&updated);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            binding->published.mesh = updated.mesh;
        } else if (source->skin != NULL && source->coordinate != NULL && binding->published.coord != source->coordinate->id) {
            conversion_warning(conversion,node,"coord", "Skin geometry does not reference the humanoid skinCoord array",
                SULFUR_X3D_DIAGNOSTIC_REFERENCE, false);
        }
    }
    uint32_t count;
    const uint32_t *children = sulfur_scene_get_definition_children(scene,definition,&count);
    for (uint32_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = hanim_publish_geometry(conversion,source,children[i],world);
    }
    return status;
}

static sulfur_status hanim_humanoid_meshes(struct conversion *conversion,const sulfur_x3d_node *node,uint32_t definition)
{
    const sulfur_x3d_document *document = conversion->document;
    struct x3d_hanim_skin skin = {
        .humanoid_definition = definition,
        .coordinate = hanim_child(conversion,node,"skinCoord","Coordinate CoordinateDouble"),
        .normal = hanim_child(conversion,node,"skinNormal","Normal"),
    };
    const sulfur_x3d_node *bind_coords = hanim_child(conversion,node,"skinBindingCoords","Coordinate CoordinateDouble");
    const sulfur_x3d_node *bind_normals = hanim_child(conversion,node,"skinBindingNormals","Normal");
    skin.bind_points = bind_coords != NULL ? sulfur_x3d_find_field(document,bind_coords->id,"point") : NULL;
    skin.bind_normals = bind_normals != NULL ? sulfur_x3d_find_field(document,bind_normals->id,"vector") : NULL;
    if (skin.coordinate == NULL) return SULFUR_STATUS_SUCCESS;
    const sulfur_x3d_field *points = sulfur_x3d_find_field(document,skin.coordinate->id,"point");
    const sulfur_x3d_field *normals = skin.normal != NULL ? sulfur_x3d_find_field(document,skin.normal->id,"vector") : NULL;
    if (points == NULL || points->count == 0) return SULFUR_STATUS_SUCCESS;
    if (points->count > X3D_GEOMETRY_ITEMS) return geometry_limit(conversion,node,"skinCoord","HAnim coordinate limit exceeded");
    skin.point_count = (uint32_t)points->count;
    if ((skin.bind_points != NULL && skin.bind_points->count != points->count) ||
        (skin.bind_normals != NULL && (normals == NULL || skin.bind_normals->count != normals->count))) {
        return invalid_field(conversion,node,"skinBindingCoords","Binding arrays must match the skin coordinate and normal arrays");
    }
    uint32_t ordered[X3D_HANIM_JOINT_LIMIT];
    skin.joint_order = ordered;
    bool has_skin = false;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document,node->first_child); child != NULL;
        child = sulfur_x3d_get_node(document,child->next_sibling)) {
        has_skin |= hanim_container(child,"skin");
        if (!hanim_container(child,"joints") || strcmp(child->type,"HAnimJoint") != 0 || child->use == NULL) continue;
        if (skin.joint_order_count == X3D_HANIM_JOINT_LIMIT) return geometry_limit(conversion,node,"joints","HAnim joint list limit exceeded");
        ordered[skin.joint_order_count++] = child->use_target;
    }
    if (!has_skin) return SULFUR_STATUS_SUCCESS;
    const char *const fields[] = {"jointBindingPositions","jointBindingRotations","jointBindingScales"};
    for (unsigned i = 0; i < 3; ++i) {
        skin.joint_fields[i] = sulfur_x3d_find_field(document,node->id,fields[i]);
        const sulfur_x3d_field *field = skin.joint_fields[i];
        if (field != NULL && field->count > 1 && field->count != skin.joint_order_count) {
            return invalid_field(conversion,node,fields[i],"Binding transforms must supply one value or use the joints list order");
        }
    }
    sulfur_scene *scene = conversion->model->scene;
    uint32_t child_count;
    const uint32_t *children = sulfur_scene_get_definition_children(scene,definition,&child_count);
    const sulfur_mat4d identity = sulfur_mat4d_identity();
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < child_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = hanim_joint_bindings(conversion,&skin,children[i],identity);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = hanim_influences(conversion,&skin);
    struct x3d_hanim_geometry source = {.skin = &skin,.coordinate = skin.coordinate,.point_count = skin.point_count};
    for (uint32_t j = 0; j < skin.count && status == SULFUR_STATUS_SUCCESS; ++j) {
        status = hanim_collect_displacers(conversion,skin.joints[j].node,j,&source);
    }
    const bool needs_deformation = source.count != 0 || skin.bind_points != NULL || skin.bind_normals != NULL ||
        skin.weights.influence_count != 0;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document,node->first_child); child != NULL && status == SULFUR_STATUS_SUCCESS;
        child = sulfur_x3d_get_node(document,child->next_sibling)) {
        if (!needs_deformation || !hanim_container(child,"skin")) continue;
        const uint32_t id = child->use != NULL ? child->use_target : child->id;
        status = hanim_publish_geometry(conversion,&source,conversion->model->bindings[id].published.definition,identity);
    }
    free(source.displacers);
    sulfur_skin_weights_destroy(&skin.weights);
    free(skin.joints);
    return status;
}

static sulfur_status hanim_meshes(struct conversion *conversion)
{
    const sulfur_x3d_document *document = conversion->document;
    sulfur_x3d *model = conversion->model;
    for (uint32_t i = 0; i < model->binding_count; ++i) {
        const uint32_t definition = model->bindings[i].published.definition;
        if (definition == UINT32_MAX) continue;
        const sulfur_x3d_node *node = sulfur_x3d_get_node(document,i);
        if (node->use != NULL) continue;
        if (strcmp(node->type,"HAnimHumanoid") == 0) {
            const sulfur_status status = hanim_humanoid_meshes(conversion,node,definition);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        } else if (strcmp(node->type,"HAnimSegment") == 0) {
            struct x3d_hanim_geometry source = {.coordinate = hanim_child(conversion,node,"coord","Coordinate CoordinateDouble")};
            sulfur_status status = hanim_collect_displacers(conversion,node,UINT32_MAX,&source);
            if (status == SULFUR_STATUS_SUCCESS && source.count != 0) {
                const sulfur_x3d_field *points = source.coordinate != NULL ? sulfur_x3d_find_field(document,source.coordinate->id,"point") : NULL;
                if (points != NULL && points->count > X3D_GEOMETRY_ITEMS) {
                    status = geometry_limit(conversion,node,"coord","HAnim segment coordinate limit exceeded");
                } else if (points != NULL && points->count != 0) {
                    source.point_count = (uint32_t)points->count;
                    status = hanim_publish_geometry(conversion,&source,definition,sulfur_mat4d_identity());
                } else {
                    conversion_warning(conversion,node,"coord", "Segment displacers require a coordinate array",
                SULFUR_X3D_DIAGNOSTIC_REFERENCE, false);
                }
            }
            free(source.displacers);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status viewpoint_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    uint32_t *definition)
{
    sulfur_x3d *model = conversion->model;
    sulfur_scene_node occurrence = sulfur_scene_node_default();
    sulfur_scene_camera camera = {.forward = {0, 0, -1}, .up = {0, 1, 0}, .minimum_fov = true,
        .vertical_fov = SULFUR_MATH_PI_F32 / 4, .near_plane = .1f, .far_plane = 1000,
        .automatic_near = true, .automatic_far = true};
    camera.frame_on_bind = node == NULL && conversion->composition->config->frame_default_viewpoint;
    const char *description = node == NULL ? "Default Viewpoint" : "Viewpoint";
    uint32_t navigation_definition = UINT32_MAX;
    occurrence.rest.translation = (sulfur_vec3f){0, 0, 10};
    occurrence.id = node == NULL ? UINT64_MAX : node->id;
    if (node != NULL) {
        inspect_fields(conversion, node, "position orientation fieldOfView description centerOfRotation jump retainUserOffsets "
            "nearDistance farDistance viewAll");
        const float near_distance = document_number(conversion,node,"nearDistance",-1);
        const float far_distance = document_number(conversion,node,"farDistance",-1);
        if (!(near_distance == -1 || (isfinite(near_distance) && near_distance > 0))) {
            return invalid_field(conversion,node,"nearDistance","Expected -1 or a positive distance");
        }
        if (!(far_distance == -1 || (isfinite(far_distance) && far_distance > 0)) ||
            (near_distance > 0 && far_distance > 0 && near_distance >= far_distance)) {
            return invalid_field(conversion,node,"farDistance","Expected -1 or a distance beyond the near plane");
        }
        camera.automatic_near = near_distance == -1;
        camera.automatic_far = far_distance == -1;
        camera.near_plane = near_distance > 0 ? near_distance : far_distance > 0 ? fminf(.1f,far_distance/10) : .1f;
        camera.far_plane = far_distance > 0 ? far_distance : fmaxf(1000,camera.near_plane*2);
        const sulfur_vec3f center = document_vector(conversion,node,"centerOfRotation",(sulfur_vec3f){0});
        camera.center_of_rotation = (sulfur_vec3d){center.x,center.y,center.z};
        camera.keep_camera_pose = !document_boolean(conversion,node,"jump");
        const sulfur_x3d_field *retain = sulfur_x3d_find_field(conversion->document,node->id,"retainUserOffsets");
        const sulfur_x3d_field *frame = sulfur_x3d_find_field(conversion->document,node->id,"viewAll");
        camera.retain_camera_offset = retain != NULL && retain->value.boolean;
        camera.frame_on_bind = frame != NULL && frame->value.boolean;
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(conversion->document,node->first_child);
            child != NULL; child = sulfur_x3d_get_node(conversion->document,child->next_sibling)) {
            if (x3d_version_four(conversion) && strcmp(child->type,"NavigationInfo") == 0 &&
                !camera.has_navigation) {
                if (child->container_field != NULL && strcmp(child->container_field,"navigationInfo") != 0) {
                    conversion_warning(conversion,child,"containerField", "Expected navigationInfo on the viewpoint",
                SULFUR_X3D_DIAGNOSTIC_STRUCTURE, false);
                    continue;
                }
                const sulfur_status status = spatial_definition(conversion,child,NULL,1,&navigation_definition);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                const sulfur_scene_node *definition = sulfur_scene_get_definition(model->scene,navigation_definition);
                if (definition != NULL) {
                    camera.navigation = definition->navigation;
                    camera.has_navigation = true;
                }
            } else if (strncmp(child->type,"Metadata",8) != 0) {
                unsupported(conversion,child,NULL,"Unsupported viewpoint child");
            }
        }
        const sulfur_x3d_field *fov = sulfur_x3d_find_field(conversion->document, node->id, "fieldOfView");
        occurrence.rest.translation = document_vector(conversion, node, "position", occurrence.rest.translation);
        const sulfur_x3d_field *rotation_field = sulfur_x3d_find_field(conversion->document, node->id, "orientation");
        if (rotation_field != NULL) {
            const double *axis_angle = rotation_field->value.numbers;
            const sulfur_vec3f axis = {(float)axis_angle[0], (float)axis_angle[1], (float)axis_angle[2]};
            if (axis_angle[3] != 0 && sulfur_quatf_from_axis_angle(axis, (float)(axis_angle[3] * conversion->angle_unit),
                &occurrence.rest.rotation) != SULFUR_STATUS_SUCCESS) {
                return invalid_field(conversion, node, "orientation", "A nonzero rotation requires a nonzero axis");
            }
        }
        if (strcmp(node->type, "OrthoViewpoint") == 0) {
            static const double default_bounds[] = {-1, -1, 1, 1};
            if (fov != NULL && fov->count != 4) {
                return invalid_field(conversion, node, "fieldOfView", "Orthographic field of view requires four bounds");
            }
            const double *bounds = fov != NULL ? fov->value.numbers : default_bounds;
            camera.orthographic = true;
            camera.orthographic_size = (sulfur_vec2f){(float)(bounds[2] - bounds[0]), (float)(bounds[3] - bounds[1])};
            camera.orthographic_center = (sulfur_vec2f){(float)(bounds[0] * .5 + bounds[2] * .5),
                (float)(bounds[1] * .5 + bounds[3] * .5)};
            if (!(camera.orthographic_size.x > 0 && camera.orthographic_size.y > 0) ||
                !isfinite(camera.orthographic_size.x) || !isfinite(camera.orthographic_size.y)) {
                return invalid_field(conversion, node, "fieldOfView", "Orthographic bounds must be finite and increasing");
            }
        } else {
            if (fov != NULL) camera.vertical_fov = (float)(fov->value.numbers[0] * conversion->angle_unit);
            if (!(camera.vertical_fov > 0 && camera.vertical_fov < SULFUR_MATH_PI_F32)) {
                return invalid_field(conversion, node, "fieldOfView", "Field of view must be between zero and pi");
            }
        }
        const sulfur_x3d_field *text = sulfur_x3d_find_field(conversion->document, node->id, "description");
        if (text != NULL && text->value.strings[0][0] != '\0') {
            description = text->value.strings[0];
        }
    }
    sulfur_status status = sulfur_transform_from_quat_f32(occurrence.rest.rotation, &occurrence.local);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    occurrence.local = sulfur_mat4f_mul(sulfur_transform_translation_f32(occurrence.rest.translation), occurrence.local);

    uint32_t count = model->description_count;
    struct x3d_viewpoint *viewpoints = grow(model->viewpoints, count, &model->viewpoint_capacity, sizeof(*viewpoints));
    if (viewpoints == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    model->viewpoints = viewpoints;
    viewpoints[count].description = strdup(description);
    if (viewpoints[count].description == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    ++model->description_count;
    camera.name = viewpoints[count].description;
    occurrence.name = camera.name;
    status = sulfur_scene_add_camera(model->scene, &camera, &occurrence.camera);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_add_definition(model->scene, &occurrence, definition);
    }
    if (status == SULFUR_STATUS_SUCCESS && navigation_definition != UINT32_MAX) {
        uint32_t edge;
        status = sulfur_scene_add_definition_child(model->scene,*definition,navigation_definition,&edge);
    }
    return status;
}

static sulfur_status load_xml_dependency(const sulfur_asset_resource *resource, const char *source,
    const sulfur_x3d_config *config, sulfur_x3d_document_diagnostic *diagnostic, sulfur_x3d_document **out)
{
    sulfur_scene_document_format format;
    if (sulfur_scene_document_identify(resource->data, resource->size, source, &format) != SULFUR_STATUS_SUCCESS ||
        format != SULFUR_SCENE_DOCUMENT_X3D) {
        conversion_diagnostic(diagnostic, SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED, NULL, "url",
            "Unsupported dependency encoding (expected X3D XML)");
        return SULFUR_STATUS_UNSUPPORTED;
    }
    return sulfur_x3d_document_load_memory(resource->data, resource->size, source, config, diagnostic, out);
}

static sulfur_status resolve_prototype_document(const sulfur_x3d_document *document,uint32_t declaration,
    const char *reference,void *user,sulfur_x3d_document_diagnostic *diagnostic,sulfur_x3d_document **out)
{
    struct composition *composition = user;
    const sulfur_x3d_config *config = composition->config;
    const sulfur_x3d_composition_limits *limits = &config->composition;
    const sulfur_x3d_node *node = sulfur_x3d_get_node(document,declaration);
    sulfur_status status = composition_status(composition);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (composition->documents >= limits->max_documents || composition->transfer.used.requests >= limits->max_requests ||
        composition->nodes >= limits->max_nodes || composition->parsed_bytes >= config->limits.max_retained_bytes ||
        composition->transfer.used.bytes >= limits->max_transfer_bytes) {
        conversion_diagnostic(diagnostic,SULFUR_X3D_DIAGNOSTIC_LIMIT,node,"url","External prototype exceeded a composition limit");
        if (diagnostic != NULL) snprintf(diagnostic->effective_url,sizeof(diagnostic->effective_url),"%s",reference);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_asset_resource resource = {0};
    sulfur_asset_location location = {0};
    size_t max_bytes;
    status = sulfur_asset_transfer_scope_begin(&composition->transfer,config->limits.max_bytes,&max_bytes);
    if (status == SULFUR_STATUS_SUCCESS)
        status = x3d_document_resolve_reference(document,declaration,reference,max_bytes,&resource,&location);
    if (status == SULFUR_STATUS_SUCCESS) {
        (void)sulfur_asset_transfer_scope_charge(&composition->transfer,resource.size);
        status = composition_status(composition);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const char *source = location.effective != NULL ? location.effective :
            location.resolved != NULL ? location.resolved : reference;
        char *canonical = strndup(source,strcspn(source,"#"));
        sulfur_x3d_config nested = *config;
        nested.limits.max_retained_bytes -= composition->parsed_bytes;
        const uint32_t nodes = limits->max_nodes-composition->nodes;
        if (nested.limits.max_nodes > nodes) nested.limits.max_nodes = nodes;
        status = canonical != NULL ? load_xml_dependency(&resource,canonical,&nested,diagnostic,out) :
            SULFUR_STATUS_ALLOCATION_FAILED;
        free(canonical);
        if (status == SULFUR_STATUS_SUCCESS) {
            const sulfur_x3d_info *info = sulfur_x3d_get_info(*out);
            composition->parsed_bytes += info->retained_bytes;
            composition->nodes += info->node_count;
            ++composition->documents;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS && diagnostic != NULL) {
        if (diagnostic->kind == SULFUR_X3D_DIAGNOSTIC_NONE) {
            conversion_diagnostic(diagnostic,status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
                SULFUR_X3D_DIAGNOSTIC_IO,node,"url",
                location.failure_reason[0] != '\0' ? location.failure_reason : sulfur_status_string(status));
        }
        resource_diagnostic_url(diagnostic,&location,reference);
        diagnostic_source_at(diagnostic,document,node);
    }
    if (resource.release != NULL) resource.release(resource.data,resource.user);
    return status;
}

static sulfur_status prepare_document(const sulfur_x3d_document *document, struct composition *composition,
    bool root_document,uint32_t dependency_depth,sulfur_x3d_document_diagnostic *diagnostic,sulfur_x3d **out)
{
    if (diagnostic != NULL) {
        *diagnostic = (sulfur_x3d_document_diagnostic){0};
    }
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    const sulfur_x3d_info *info = sulfur_x3d_get_info(document);
    if (info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_x3d *model = calloc(1, sizeof(*model));
    if (model == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    atomic_init(&model->references, 1);
    sulfur_status expansion = x3d_document_expand_prototypes(document,dependency_depth+composition->inherited_depth,
        resolve_prototype_document,composition,
        diagnostic,&model->expanded_document);
    if (expansion == SULFUR_STATUS_SUCCESS && model->expanded_document != NULL) {
        const sulfur_x3d_info *expanded = sulfur_x3d_get_info(model->expanded_document);
        const uint32_t nodes = expanded->node_count-info->node_count;
        const size_t bytes = expanded->retained_bytes-info->retained_bytes;
        if (nodes > composition->config->composition.max_nodes-composition->nodes ||
            bytes > composition->config->limits.max_retained_bytes-composition->parsed_bytes) {
            expansion = SULFUR_STATUS_INVALID_RANGE;
            conversion_diagnostic(diagnostic,SULFUR_X3D_DIAGNOSTIC_LIMIT,NULL,NULL,"Expanded prototype composition limit exceeded");
            diagnostic_source(diagnostic,document);
        } else {
            composition->nodes += nodes;
            composition->parsed_bytes += bytes;
            document = model->expanded_document;
            info = expanded;
        }
    }
    if (expansion != SULFUR_STATUS_SUCCESS) {
        sulfur_x3d_destroy(model);
        return expansion;
    }
    if (info->source != NULL) {
        model->source = strdup(info->source);
        if (model->source == NULL) {
            sulfur_x3d_destroy(model);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    if (info->title != NULL) {
        model->info.title = strdup(info->title);
        if (model->info.title == NULL) {
            sulfur_x3d_destroy(model);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    if (info->node_count != 0) {
        model->bindings = calloc(info->node_count, sizeof(*model->bindings));
        if (model->bindings == NULL) {
            sulfur_x3d_destroy(model);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        model->binding_count = info->node_count;
        for (uint32_t i = 0; i < info->node_count; ++i) {
            const sulfur_x3d_node *node = sulfur_x3d_get_node(document, i);
            if (model->expanded_document != NULL && x3d_document_proto_failure(document,i) == NULL) {
                size_t count, omitted;
                const sulfur_x3d_document_diagnostic *attempts = x3d_document_proto_diagnostics(document,i,&count,&omitted);
                for (size_t k = 0; k < count; ++k) record_diagnostic(model,&attempts[k]);
                model->info.dropped_diagnostic_count += omitted;
            }
            const uint32_t depth = x3d_document_dependency_depth(document,i);
            if (depth > model->external_depth) model->external_depth = depth;
            model->bindings[i].root_definition = UINT32_MAX;
            model->bindings[i].acoustic_source = UINT32_MAX;
            model->bindings[i].published = (sulfur_x3d_binding){
                .source_node = node->use == NULL ? i : node->use_target, .definition = UINT32_MAX,
                .mesh = UINT32_MAX, .appearance = UINT32_MAX, .material = UINT32_MAX, .back_material = UINT32_MAX,
                .coord = UINT32_MAX, .normal = UINT32_MAX, .color = UINT32_MAX, .texcoord = UINT32_MAX, .fog_coord = UINT32_MAX,
                .texture = UINT32_MAX, .image = UINT32_MAX, .texture_transform = UINT32_MAX, .font_style = UINT32_MAX,
                .light = UINT32_MAX};
        }
    }
    struct conversion conversion = {.document = document, .model = model, .diagnostic = diagnostic,
        .composition = composition, .default_material = UINT32_MAX, .angle_unit = 1.0, .length_unit = 1.0};
    for (size_t i = 0; i < info->metadata_count; ++i) {
        const sulfur_x3d_metadata *entry = sulfur_x3d_get_metadata(document, i);
        if (entry->kind == SULFUR_X3D_UNIT) {
            if (strcmp(entry->category, "angle") == 0) conversion.angle_unit = entry->conversion_factor;
            if (strcmp(entry->category, "length") == 0) conversion.length_unit = entry->conversion_factor;
        }
    }
    model->headlight = UINT32_MAX;
    model->initial_navigation = UINT32_MAX;
    model->initial_background = model->initial_fog = UINT32_MAX;
    model->default_view = UINT32_MAX;
    sulfur_status status = sulfur_scene_create(NULL, &model->scene);
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_scene_limits limits = {.max_depth = X3D_SCENE_DEPTH, .max_occurrences = X3D_SCENE_OCCURRENCES};
        status = sulfur_scene_set_limits(model->scene, &limits);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_set_axes(model->scene, (sulfur_scene_axes){
            SULFUR_SCENE_AXIS_NEGATIVE_X, SULFUR_SCENE_AXIS_POSITIVE_Y, SULFUR_SCENE_AXIS_POSITIVE_Z},
            conversion.length_unit);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = prepare_interpolators(&conversion, info->node_count);
    if (status == SULFUR_STATUS_SUCCESS) status = nurbs_sets(&conversion, info->node_count);
    bool navigation_set = false, headlight = true, extra_headlight = false;
    const sulfur_x3d_node *failed_node = NULL;
    for (const sulfur_x3d_node *node = sulfur_x3d_get_node(document, info->first_node);
         node != NULL && status == SULFUR_STATUS_SUCCESS; node = sulfur_x3d_get_node(document, node->next_sibling)) {
        status = composition_status(composition);
        if (status != SULFUR_STATUS_SUCCESS) {
            failed_node = node;
            break;
        }
        if (strcmp(node->type, "Shape") == 0 || strcmp(node->type, "Group") == 0 || strcmp(node->type,"Anchor") == 0 ||
            strcmp(node->type, "Transform") == 0 || strcmp(node->type, "Switch") == 0 || strcmp(node->type, "Viewpoint") == 0 || strcmp(node->type, "OrthoViewpoint") == 0 ||
            strcmp(node->type, "NurbsSet") == 0 || strcmp(node->type, "ViewpointGroup") == 0 ||
            strcmp(node->type, "Inline") == 0 || strcmp(node->type, "LOD") == 0 || strcmp(node->type, "Billboard") == 0 ||
            strcmp(node->type, "Collision") == 0 || strcmp(node->type,"NavigationInfo") == 0 ||
            strcmp(node->type,"Background") == 0 || strcmp(node->type,"TextureBackground") == 0 ||
            strcmp(node->type,"Fog") == 0 || strcmp(node->type,"LocalFog") == 0 || strcmp(node->type,"TimeSensor") == 0 ||
            audio_group_node(node->type) || audio_source_node(node->type) ||
            hanim_transform(node->type) || strcmp(node->type,"HAnimSegment") == 0 ||
            x3d_interpolator_type(node->type) != NULL || x3d_sensor_kind(node->type) != SENSOR_NONE ||
            event_utility(node->type) || metadata_node(node) || strcmp(node->type,"WorldInfo") == 0 ||
            authored_light_type(node) != SULFUR_LIGHT_UNSUPPORTED) {
            uint32_t *definition = &model->bindings[node->id].root_definition;
            status = spatial_definition(&conversion,node,NULL,1,definition);
            if (status == SULFUR_STATUS_SUCCESS && *definition != UINT32_MAX && x3d_document_behavior_node(document,node->id)) {
                sulfur_scene_node hidden = *sulfur_scene_get_definition(model->scene,*definition);
                hidden.visible = false;
                status = sulfur_scene_set_definition(model->scene,*definition,&hidden);
            }
            if (status == SULFUR_STATUS_SUCCESS && strcmp(node->type,"NavigationInfo") == 0 && *definition != UINT32_MAX) {
                const bool enabled = sulfur_scene_get_definition(model->scene,*definition)->navigation.headlight;
                if (!navigation_set) headlight = enabled;
                else extra_headlight |= enabled;
                navigation_set = true;
            }
        } else if (token_in("ROUTE IMPORT EXPORT ProtoDeclare ExternProtoDeclare HAnimMotion",node->type) ||
            resolved_node(&conversion,node,"children",false) == NULL) {
            continue;
        } else {
            unsupported(&conversion, node, NULL, "Node is outside primitive conversion");
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            failed_node = node;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && root_document && model->description_count == 0) {
        status = viewpoint_from_document(&conversion, NULL, &model->default_view);
    }
    for (uint32_t i = 0; status == SULFUR_STATUS_SUCCESS && i < info->node_count; ++i) {
        const uint32_t primary = x3d_document_proto_root(document,i);
        if (primary != UINT32_MAX) model->bindings[i].published.definition = model->bindings[primary].published.definition;
    }
    model->default_headlight = root_document && (headlight || extra_headlight);
    for (uint32_t i = 0; i < conversion.material_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        uint32_t index;
        status = sulfur_scene_add_material(model->scene, &conversion.materials[i], composition->images, composition->image_count, &index);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = publish_resources(&conversion);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = hanim_meshes(&conversion);
    }
    free(conversion.materials);
    if (model->diagnostic_allocation_failed) status = SULFUR_STATUS_ALLOCATION_FAILED;
    if (status != SULFUR_STATUS_SUCCESS) {
        if (diagnostic != NULL && diagnostic->kind == SULFUR_X3D_DIAGNOSTIC_NONE) {
            conversion_diagnostic(diagnostic, SULFUR_X3D_DIAGNOSTIC_CONVERSION, failed_node, NULL, sulfur_status_string(status));
        }
        if (diagnostic != NULL && diagnostic->source[0] == '\0') diagnostic_source_at(diagnostic, document, failed_node);
        sulfur_x3d_destroy(model);
        return status;
    }
    model->asset = sulfur_scene_get_asset(model->scene);
    *out = model;
    return SULFUR_STATUS_SUCCESS;
}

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

static void release_inline_instance(struct inline_instance *instance)
{
    if (instance->children != NULL) {
        for (uint32_t i = 0; i < instance->model->binding_count; ++i) {
            if (instance->children[i] != NULL) {
                release_inline_instance(instance->children[i]);
                free(instance->children[i]);
            }
        }
    }
    free(instance->children);
    free(instance->definitions);
    free(instance->mesh_copies);
}

static void discard_images(struct composition *composition, uint32_t count, size_t bytes)
{
    while (composition->image_count > count) {
        sulfur_mesh_image *image = &composition->images[--composition->image_count];
        free((void *)image->path);
        sulfur_image_destroy((sulfur_image *)image->image);
    }
    composition->image_bytes = bytes;
}

static void inline_diagnostic(struct composition *composition, const struct inline_instance *instance,
    const sulfur_x3d_node *node, const char *reason, sulfur_x3d_diagnostic_kind kind, bool record)
{
    sulfur_x3d_scene_info *info = &composition->root->info;
    sulfur_x3d_document_diagnostic diagnostic;
    conversion_diagnostic(&diagnostic, kind, node, "url", reason);
    diagnostic_source_at(&diagnostic, instance->document, node);
    if (info->inline_failure_count++ == 0) info->first_inline_failure = diagnostic;
    if (record) record_diagnostic(composition->root, &diagnostic);
}

static void resource_diagnostic_url(sulfur_x3d_document_diagnostic *diagnostic, const sulfur_asset_location *location,
    const char *reference)
{
    const char *url = location->failure_url[0] != '\0' ? location->failure_url :
        location->effective != NULL ? location->effective : location->resolved != NULL ? location->resolved : reference;
    snprintf(diagnostic->effective_url,sizeof(diagnostic->effective_url),"%s",url);
}

static sulfur_status resolve_composed_model_asset(const char *source, const char *reference, size_t limit, void *user,
    sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    struct composition *composition = user;
    const sulfur_x3d_config *config = composition->config;
    sulfur_status status = composition_status(composition);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = sulfur_asset_transfer_scope_begin(&composition->transfer,limit,&limit);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = asset_resolve(source,reference,limit,false,config->resolve_relative,config->resolve,
        config->resolve_user,resource,location,NULL);
    if (status == SULFUR_STATUS_SUCCESS) (void)sulfur_asset_transfer_scope_charge(&composition->transfer,resource->size);
    return status;
}

static bool composed_model_cancelled(void *user)
{
    return composition_status(user) != SULFUR_STATUS_SUCCESS;
}

static uint32_t inline_definition_slots(const sulfur_scene_asset *asset)
{
    return asset->native_scene != NULL ? sulfur_scene_definition_slots(asset) : asset->node_count;
}

static sulfur_status prepare_model_inline(const sulfur_asset_resource *resource, const char *source,
    sulfur_scene_document_format format, const sulfur_x3d_config *config, size_t retained_limit,
    sulfur_x3d_document_diagnostic *diagnostic, sulfur_x3d **out)
{
    if (retained_limit == 0) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_x3d_config defaults;
    sulfur_x3d_config_default(&defaults);
    const size_t source_limit = config->limits.max_bytes != 0 ?
        config->limits.max_bytes : defaults.limits.max_bytes;
    const size_t transfer_limit = config->composition.max_transfer_bytes != 0 ?
        config->composition.max_transfer_bytes : defaults.composition.max_transfer_bytes;
    const size_t image_limit = config->composition.max_image_bytes != 0 ?
        config->composition.max_image_bytes : defaults.composition.max_image_bytes;
    const uint32_t request_limit = config->composition.max_requests != 0 ?
        config->composition.max_requests : defaults.composition.max_requests;
    sulfur_gltf_config gltf;
    sulfur_gltf_config_default(&gltf);
    gltf.limits.max_retained_bytes = retained_limit;
    gltf.limits.max_source_bytes = source_limit;
    gltf.limits.max_duration_ms = config->composition.max_duration_ms;
    gltf.limits.max_external_bytes = transfer_limit;
    gltf.limits.max_external_requests = request_limit;
    gltf.max_decoded_image_bytes = image_limit;
    sulfur_obj_config obj;
    sulfur_obj_config_default(&obj);
    sulfur_obj_profile obj_profile = {0};
    obj.profile = &obj_profile;
    obj.max_retained_bytes = retained_limit;
    obj.max_source_bytes = source_limit;
    obj.max_external_bytes = transfer_limit;
    obj.max_references = request_limit;
    obj.max_decoded_bytes = image_limit;
    sulfur_fbx_config fbx;
    sulfur_fbx_config_default(&fbx);
    sulfur_fbx_profile fbx_profile = {0};
    fbx.profile = &fbx_profile;
    fbx.max_retained_bytes = retained_limit;
    fbx.max_source_bytes = source_limit;
    fbx.max_nodes = config->composition.max_nodes != 0 ? config->composition.max_nodes : defaults.composition.max_nodes;
    fbx.max_external_bytes = transfer_limit;
    fbx.max_external_resources = request_limit;
    fbx.max_decoded_bytes = image_limit;
    const sulfur_model_config adapters = {.gltf = &gltf, .obj = &obj, .fbx = &fbx};
    const sulfur_scene_document_config options = {
        .format = format, .model = &adapters,
        .resolver = {.relative = config->resolve_relative, .path = config->resolve, .user = config->resolve_user},
        .cancelled = config->cancelled, .cancel_user = config->cancel_user,
    };
    sulfur_scene_document_diagnostic details = {0};
    sulfur_scene_document *asset = NULL;
    sulfur_status status = sulfur_scene_document_load_memory(resource->data, resource->size, source, &options,
        &details, &asset);
    if (status != SULFUR_STATUS_SUCCESS) {
        conversion_diagnostic(diagnostic, status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
            status == SULFUR_STATUS_UNSUPPORTED ? SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED : SULFUR_X3D_DIAGNOSTIC_CONVERSION,
            NULL, "url", details.reason[0] != '\0' ? details.reason : sulfur_status_string(status));
        return status;
    }
    sulfur_x3d *model = calloc(1, sizeof(*model));
    if (model != NULL) {
        atomic_init(&model->references, 1);
        model->external_model = asset;
        model->source = strdup(source);
    }
    if (model == NULL || model->source == NULL) {
        if (model != NULL) {
            sulfur_x3d_destroy(model);
        } else {
            sulfur_scene_document_destroy(asset);
        }
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    model->asset = sulfur_scene_document_get_scene(asset);
    model->route_scope_count = 1;
    model->composed_nodes = model->asset->node_count;
    const sulfur_gltf_scene_sources *sources = sulfur_model_get_gltf_sources(sulfur_scene_document_get_model(asset));
    model->geometry_bytes = sources != NULL ? sources->accounted_bytes :
        obj_profile.retained_bytes + fbx_profile.retained_bytes;
    model->retained_bytes[0] = model->geometry_bytes;
    *out = model;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_x3d_diagnostic_kind inline_encoding_diagnostic(const sulfur_asset_resource *resource)
{
    if ((resource->size >= 5 && memcmp(resource->data, "#X3D ", 5) == 0) ||
        (resource->size >= 6 && memcmp(resource->data, "#VRML ", 6) == 0) ||
        (resource->size >= 4 && memcmp(resource->data, "\xe0\0\0\1", 4) == 0))
        return SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED;
    return SULFUR_X3D_DIAGNOSTIC_RESOURCE_DECODING;
}

static sulfur_status prepare_inline_candidate(struct conversion *conversion, const struct inline_instance *parent,
    const sulfur_asset_resource *resource, const sulfur_asset_location *location, const char *reference,
    uint32_t dependency_depth,sulfur_x3d_document_diagnostic *diagnostic,sulfur_x3d **out)
{
    struct composition *composition = conversion->composition;
    const sulfur_x3d_composition_limits *limits = &composition->config->composition;
    const char *identity = location->effective != NULL ? location->effective : location->resolved;
    if (identity == NULL && composition->config->resolve_relative == NULL) {
        identity = reference;
    }
    const char *source = identity != NULL ? identity : reference;
    *out = NULL;
    if (identity != NULL) {
        for (const struct inline_instance *ancestor = parent; ancestor != NULL; ancestor = ancestor->parent) {
            const char *active = ancestor->model->source;
            if (ancestor->model->canonical_source &&
                sulfur_asset_location_matches(location,identity,active)) {
                conversion_diagnostic(diagnostic, SULFUR_X3D_DIAGNOSTIC_REFERENCE, NULL, NULL, "Recursive Inline inclusion");
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        for (sulfur_x3d *loaded = composition->root->next_document; loaded != NULL; loaded = loaded->next_document) {
            if (loaded->canonical_source && loaded->source != NULL && strcmp(identity,loaded->source) == 0) {
                *out = loaded;
                return SULFUR_STATUS_SUCCESS;
            }
        }
    }
    if (composition->documents >= limits->max_documents || composition->nodes >= limits->max_nodes ||
        composition->definitions >= limits->max_definitions ||
        composition->parsed_bytes >= composition->config->limits.max_retained_bytes) {
        conversion_diagnostic(diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, NULL, NULL,
            "Composed document, node, definition or parser memory limit exceeded");
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_scene_document_format format;
    sulfur_status status = sulfur_scene_document_identify(resource->data, resource->size, source, &format);
    if (status != SULFUR_STATUS_SUCCESS) {
        const sulfur_x3d_diagnostic_kind kind = inline_encoding_diagnostic(resource);
        conversion_diagnostic(diagnostic, kind, NULL, "url", kind == SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED ?
            "Unsupported Inline encoding" : "Unrecognized Inline scene data");
        return status;
    }
    sulfur_x3d_config config = *composition->config;
    if (format != SULFUR_SCENE_DOCUMENT_X3D) {
        config.resolve_relative = resolve_composed_model_asset;
        config.resolve_user = composition;
        config.cancelled = composed_model_cancelled;
        config.cancel_user = composition;
        sulfur_x3d *model = NULL;
        status = prepare_model_inline(resource, source, format, &config,
            limits->max_geometry_bytes - composition->geometry_bytes, diagnostic, &model);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (model->composed_nodes > limits->max_nodes - composition->nodes) {
            sulfur_x3d_destroy(model);
            return SULFUR_STATUS_INVALID_RANGE;
        }
        ++composition->documents;
        composition->nodes += model->composed_nodes;
        composition->geometry_bytes += model->geometry_bytes;
        model->canonical_source = identity != NULL;
        model->document_index = composition->root->info.document_count++;
        composition->last->next_document = model;
        composition->last = model;
        *out = model;
        return SULFUR_STATUS_SUCCESS;
    }
    config.limits.max_retained_bytes -= composition->parsed_bytes;
    const uint32_t available_nodes = limits->max_nodes - composition->nodes;
    if (config.limits.max_nodes > available_nodes) {
        config.limits.max_nodes = available_nodes;
    }
    sulfur_x3d_document *parsed = NULL;
    status = sulfur_x3d_document_load_memory(resource->data, resource->size, source, &config, diagnostic, &parsed);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    ++composition->documents;
    const sulfur_x3d_info *parsed_info = sulfur_x3d_get_info(parsed);
    composition->nodes += parsed_info->node_count;
    composition->parsed_bytes += parsed_info->retained_bytes;
    const uint32_t image_count = composition->image_count;
    const size_t image_bytes = composition->image_bytes;
    sulfur_x3d *model = NULL;
    status = prepare_document(parsed,composition,false,dependency_depth,diagnostic,&model);
    if (status == SULFUR_STATUS_SUCCESS &&
        sulfur_scene_definition_slots(model->asset) > limits->max_definitions - composition->definitions) {
        conversion_diagnostic(diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, NULL, NULL, "Composed definition limit exceeded");
        status = SULFUR_STATUS_INVALID_RANGE;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const double ratio = model->asset->unit_meters / parent->model->asset->unit_meters;
        const double world_ratio = model->asset->unit_meters / composition->root->asset->unit_meters;
        if (!(ratio >= FLT_MIN && ratio <= FLT_MAX && world_ratio >= FLT_MIN && world_ratio <= FLT_MAX / 1000)) {
            conversion_diagnostic(diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, NULL, NULL,
                "Inline units exceed the Scene transform range");
            status = SULFUR_STATUS_INVALID_RANGE;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_x3d_destroy(model);
        discard_images(composition, image_count, image_bytes);
        sulfur_x3d_document_destroy(parsed);
        return status;
    }
    model->imported_document = parsed;
    model->canonical_source = identity != NULL;
    model->document_index = composition->root->info.document_count++;
    composition->last->next_document = model;
    composition->last = model;
    composition->geometry_bytes += model->geometry_bytes;
    composition->interpolator_bytes += model->interpolator_bytes;
    composition->interpolator_count += model->interpolator_count;
    if (composition->root->info.unsupported_count == 0 && model->info.unsupported_count != 0) {
        composition->root->info.first_unsupported = model->info.first_unsupported;
    }
    composition->root->info.unsupported_count += model->info.unsupported_count;
    for (size_t i = 0; i < model->info.diagnostic_count; ++i) retain_diagnostic(composition->root, &model->info.diagnostics[i]);
    composition->root->info.dropped_diagnostic_count += model->info.dropped_diagnostic_count;
    free((void *)model->info.diagnostics);
    model->info.diagnostics = NULL;
    model->info.diagnostic_count = model->diagnostic_capacity = 0;
    if (composition->root->info.mapping_fallback_count == 0 && model->info.mapping_fallback_count != 0) {
        composition->root->info.first_mapping_fallback = model->info.first_mapping_fallback;
    }
    composition->root->info.mapping_fallback_count += model->info.mapping_fallback_count;
    *out = model;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status discover_inline(struct composition *composition, struct inline_instance *instance)
{
    sulfur_x3d *model = instance->model;
    if (model->inline_count == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    instance->children = calloc(model->binding_count, sizeof(*instance->children));
    if (instance->children == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_x3d_composition_limits *limits = &composition->config->composition;
    struct conversion conversion = {.document = instance->document, .model = model, .composition = composition};
    for (uint32_t i = 0; i < model->binding_count; ++i) {
        if (!model->bindings[i].inline_node) {
            continue;
        }
        sulfur_status status = composition_status(composition);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        const sulfur_x3d_node *node = sulfur_x3d_get_node(instance->document, i);
        const sulfur_x3d_field *urls = sulfur_x3d_find_field(instance->document, i, "url");
        if (urls == NULL || urls->count == 0 || !document_boolean(&conversion, node, "load")) {
            continue;
        }
        const uint32_t dependency_depth = instance->depth+x3d_document_dependency_depth(instance->document,node->id);
        if (dependency_depth+composition->inherited_depth >= limits->max_inline_depth ||
            dependency_depth >= X3D_SCENE_DEPTH-1) {
            inline_diagnostic(composition, instance, node, "Inline depth limit exceeded", SULFUR_X3D_DIAGNOSTIC_LIMIT, true);
            continue;
        }
        sulfur_x3d *imported = NULL;
        size_t selected = 0;
        char failures[192] = {0};
        size_t used = 0;
        sulfur_x3d_diagnostic_kind kind = SULFUR_X3D_DIAGNOSTIC_REFERENCE;
        enum { MAX_ATTEMPTS_RETAINED = 8 };
        sulfur_x3d_document_diagnostic *attempts = NULL;
        size_t attempt_count = 0, omitted = 0;
        for (size_t candidate = 0; candidate < urls->count; ++candidate) {
            const char *reference = urls->value.strings[candidate];
            sulfur_x3d_document_diagnostic diagnostic = {0};
            sulfur_asset_resource resource;
            sulfur_asset_location location;
            status = composition_resource(&conversion, node, candidate, composition->config->limits.max_bytes,
                &resource, &location);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = prepare_inline_candidate(&conversion,instance,&resource,&location,reference,dependency_depth+1,&diagnostic,
                    &imported);
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                if (diagnostic.kind == SULFUR_X3D_DIAGNOSTIC_NONE) {
                    conversion_diagnostic(&diagnostic,status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
                        SULFUR_X3D_DIAGNOSTIC_IO,node,"url",
                        location.failure_reason[0] != '\0' ? location.failure_reason :
                        status == SULFUR_STATUS_INVALID_RANGE ? "resource or composition limit exceeded" : sulfur_status_string(status));
                }
                resource_diagnostic_url(&diagnostic,&location,reference);
                if (diagnostic.source[0] == '\0') {
                    const char *source = x3d_document_url_source(instance->document,node->id,"url",&diagnostic);
                    if (source != NULL) snprintf(diagnostic.source,sizeof(diagnostic.source),"%s",source);
                }
            }
            if (resource.release != NULL) {
                resource.release(resource.data, resource.user);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                const uint32_t definitions = inline_definition_slots(imported->asset) + (imported->external_model != NULL);
                const double ratio = imported->asset->unit_meters / model->asset->unit_meters;
                const double world_ratio = imported->asset->unit_meters / composition->root->asset->unit_meters;
                if (definitions <= limits->max_definitions - composition->definitions &&
                    ratio >= FLT_MIN && ratio <= FLT_MAX && world_ratio >= FLT_MIN && world_ratio <= FLT_MAX / 1000) {
                    composition->definitions += definitions;
                    selected = candidate;
                    break;
                }
                imported = NULL;
                status = SULFUR_STATUS_INVALID_RANGE;
            }
            if (status == SULFUR_STATUS_ALLOCATION_FAILED || status == SULFUR_STATUS_RESOURCE_BUSY) {
                free(attempts);
                return status;
            }
            if (diagnostic.kind != SULFUR_X3D_DIAGNOSTIC_NONE) {
                if (attempts == NULL) {
                    attempts = malloc(MAX_ATTEMPTS_RETAINED*sizeof(*attempts));
                    if (attempts == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
                }
                if (attempt_count < MAX_ATTEMPTS_RETAINED) attempts[attempt_count++] = diagnostic;
                else ++omitted;
            }
            if (diagnostic.kind != SULFUR_X3D_DIAGNOSTIC_NONE) {
                kind = diagnostic.kind == SULFUR_X3D_DIAGNOSTIC_IO ? SULFUR_X3D_DIAGNOSTIC_REFERENCE : diagnostic.kind;
            } else if (status == SULFUR_STATUS_INVALID_RANGE) {
                kind = SULFUR_X3D_DIAGNOSTIC_LIMIT;
            }
            if (used < sizeof(failures) - 1) {
                const int written = snprintf(failures + used, sizeof(failures) - used, "%s%.35s: %.78s",
                    used == 0 ? "" : "; ", reference,
                    diagnostic.reason[0] != '\0' ? diagnostic.reason :
                    status == SULFUR_STATUS_INVALID_RANGE ? "resource or composition limit exceeded" :
                        sulfur_status_string(status));
                if (written > 0) {
                    const size_t remaining = sizeof(failures) - used - 1;
                    used += (size_t)written < remaining ? (size_t)written : remaining;
                }
            }
            if (composition->transfer.used.requests >= limits->max_requests || composition->transfer.used.bytes >= limits->max_transfer_bytes) {
                break;
            }
        }
        if (imported == NULL) {
            inline_diagnostic(composition, instance, node, failures, kind, attempt_count == 0);
            for (size_t i = 0; i < attempt_count; ++i) record_diagnostic(composition->root,&attempts[i]);
            composition->root->info.dropped_diagnostic_count += omitted;
            free(attempts);
            continue;
        }
        for (size_t i = 0; i < attempt_count; ++i) {
            attempts[i].recovered = true;
            record_diagnostic(composition->root,&attempts[i]);
        }
        composition->root->info.dropped_diagnostic_count += omitted;
        free(attempts);
        struct inline_instance *child = calloc(1, sizeof(*child));
        if (child == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        *child = (struct inline_instance){.parent = instance, .model = imported,
            .document = imported->expanded_document != NULL ? imported->expanded_document : imported->imported_document,
            .depth = dependency_depth+1,.candidate = selected};
        instance->children[i] = child;
        status = discover_inline(composition, child);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status publish_documents(struct composition *composition, sulfur_scene *scene)
{
    for (sulfur_x3d *model = composition->root; model != NULL; model = model->next_document) {
        sulfur_status status = composition_status(composition);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (model->external_model != NULL) continue;
        const sulfur_scene_asset *asset = model->asset;
        sulfur_scene_resource_offsets offsets;
        status = sulfur_scene_append_resources(scene,asset,composition->images,composition->image_count,&offsets);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        model->mesh_offset = offsets.mesh;
        model->material_offset = offsets.material;
        model->camera_offset = offsets.camera;
        model->light_offset = offsets.light;
        for (struct x3d_mesh *mesh = model->meshes; mesh != NULL; mesh = mesh->next) {
            for (uint32_t i = 0; i < mesh->asset.material_count; ++i) mesh->shared_materials[i] += offsets.material;
        }
        for (uint32_t i = 0; i < asset->camera_count; ++i) {
            const sulfur_scene_camera *camera = &asset->cameras[i];
            if (camera->has_navigation) composition->root->default_headlight |= camera->navigation.headlight;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

enum { X3D_ROUTE_LIMIT = 4096, X3D_ROUTE_TARGET_LIMIT = 65536 };

enum x3d_route_node_kind {
    ROUTE_NONE, ROUTE_TIMER, ROUTE_INTERPOLATOR, ROUTE_TRANSFORM, ROUTE_MATERIAL,
    ROUTE_LIGHT, ROUTE_TEXTURE, ROUTE_VIEW, ROUTE_NAVIGATION, ROUTE_BACKGROUND, ROUTE_FOG,
    ROUTE_SWITCH, ROUTE_COORDINATE, ROUTE_NORMAL, ROUTE_SENSOR, ROUTE_BOOLEAN_FILTER, ROUTE_TIME_TRIGGER,
    ROUTE_BOOLEAN_TRIGGER, ROUTE_INTEGER_TRIGGER, ROUTE_INTEGER_SEQUENCE,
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
    bool inline_load, inline_loaded;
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
    sulfur_x3d_route_info info;
    uint32_t from, to;
    uint32_t from_import, to_import;
};

struct x3d_name_binding {
    sulfur_x3d_name_info info;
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

static void release_motion(struct x3d_motion *motion)
{
    if (motion == NULL) return;
    for (uint32_t i = 0; i < motion->group_count; ++i) free(motion->groups[i].name);
    free(motion->groups);
    free(motion->name);
    free(motion->description);
    free(motion->joints);
    free(motion->channels);
    free(motion->values);
    free(motion->enabled_channels);
    free(motion);
}

static size_t motion_token(const char **cursor,const char **token)
{
    const char *const separator = " ,\t\r\n";
    *token = *cursor+strspn(*cursor,separator);
    const size_t length = strcspn(*token,separator);
    *cursor = *token+length;
    return length;
}

static int motion_channel(const char *name,size_t length)
{
    static const char *const kinds[] = {"position","rotation","scale","translation"};
    if (length == 0 || name[0] < 'X' || name[0] > 'Z') return -1;
    for (unsigned i = 0; i < sizeof(kinds)/sizeof(*kinds); ++i) {
        if (length == strlen(kinds[i])+1 && memcmp(name+1,kinds[i],length-1) == 0) {
            return (int)((i == 3 ? 0 : 3*i)+(unsigned)(name[0]-'X'));
        }
    }
    return -1;
}

static sulfur_status motion_layout(struct x3d_motion *motion)
{
    const char *joints = motion->joints, *channels = motion->channels, *token;
    uint32_t capacity = 0;
    for (size_t length = motion_token(&joints,&token); length != 0; length = motion_token(&joints,&token)) {
        if (motion->group_count == X3D_MOTION_GROUPS || length > 255) return SULFUR_STATUS_INVALID_RANGE;
        const char *size_token;
        size_t size_length = motion_token(&channels,&size_token);
        if (size_length != 1 || *size_token < '0' || *size_token > '9') return SULFUR_STATUS_INVALID_ARGUMENT;
        void *grown = grow(motion->groups,motion->group_count,&capacity,sizeof(*motion->groups));
        if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        motion->groups = grown;
        struct x3d_motion_group *group = &motion->groups[motion->group_count++];
        *group = (struct x3d_motion_group){.first = motion->channel_count,.count = (uint8_t)(*size_token-'0')};
        group->name = strndup(token,length);
        if (group->name == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        unsigned used = 0;
        for (unsigned i = 0; i < group->count; ++i) {
            const char *channel;
            const size_t channel_length = motion_token(&channels,&channel);
            const int id = motion_channel(channel,channel_length);
            if (id < 0 || (used & (1U << id)) != 0) return SULFUR_STATUS_INVALID_ARGUMENT;
            used |= 1U << id;
            group->channels[i] = (uint8_t)id;
        }
        motion->channel_count += group->count;
    }
    if (motion_token(&channels,&token) != 0) return SULFUR_STATUS_INVALID_ARGUMENT;
    motion->bytes = sizeof(*motion)+(size_t)capacity*sizeof(*motion->groups)+strlen(motion->name)+1+
        strlen(motion->description)+1+strlen(motion->joints)+1+strlen(motion->channels)+1;
    for (uint32_t i = 0; i < motion->group_count; ++i) motion->bytes += strlen(motion->groups[i].name)+1;
    return SULFUR_STATUS_SUCCESS;
}

static const char *motion_string(const sulfur_x3d_document *document,uint32_t node,const char *name)
{
    const sulfur_x3d_field *field = sulfur_x3d_find_field(document,node,name);
    return field != NULL ? field->value.strings[0] : "";
}

static int32_t motion_integer(const sulfur_x3d_document *document,uint32_t node,const char *name,int32_t fallback)
{
    const sulfur_x3d_field *field = sulfur_x3d_find_field(document,node,name);
    return field != NULL ? field->value.integers[0] : fallback;
}

static sulfur_status motion_frame_data(struct x3d_motion *motion,const double *values,size_t length)
{
    if (length > X3D_GEOMETRY_ITEMS || (length != 0 && (motion->channel_count == 0 || length%motion->channel_count != 0))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t frames = motion->channel_count != 0 ? (uint32_t)(length/motion->channel_count) : 0;
    for (uint32_t g = 0; g < motion->group_count; ++g) {
        const struct x3d_motion_group *group = &motion->groups[g];
        for (uint32_t c = 0; c < group->count; ++c) {
            for (uint32_t f = 0; f < frames; ++f) {
                const double value = values[(size_t)f*motion->channel_count+group->first+c];
                if (!isfinite(value) || fabs(value) > FLT_MAX || (group->channels[c] >= 6 && value <= 0)) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
            }
        }
    }
    motion->frame_count = frames;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status prepare_motion(struct conversion *conversion,const sulfur_x3d_node *source,struct x3d_motion **out)
{
    const sulfur_x3d_document *document = conversion->document;
    const uint32_t id = source->id;
    const sulfur_x3d_field *data = sulfur_x3d_find_field(document,id,"values");
    const sulfur_x3d_field *mask = sulfur_x3d_find_field(document,id,"channelsEnabled");
    const sulfur_x3d_field *loop = sulfur_x3d_find_field(document,id,"loop");
    const sulfur_x3d_field *duration = sulfur_x3d_find_field(document,id,"frameDuration");
    const size_t length = data != NULL ? data->count : 0;
    const size_t flags = mask != NULL ? mask->count : 0;
    const size_t bytes = length*sizeof(double)+flags*sizeof(bool);
    const size_t available = X3D_INTERPOLATOR_BYTES-conversion->composition->interpolator_bytes;
    if (bytes > available) {
        return geometry_limit(conversion,source,"values","HAnim motion data exceeds the composition animation limit");
    }
    struct x3d_motion *motion = calloc(1,sizeof(*motion));
    if (motion == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    *out = motion;
    motion->name = strdup(motion_string(document,id,"name"));
    motion->description = strdup(motion_string(document,id,"description"));
    motion->joints = strdup(motion_string(document,id,"joints"));
    motion->channels = strdup(motion_string(document,id,"channels"));
    if (motion->name == NULL || motion->description == NULL || motion->joints == NULL || motion->channels == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = motion_layout(motion);
    if (status == SULFUR_STATUS_INVALID_ARGUMENT) return invalid_field(conversion,source,"channels","Invalid HAnim joint or channel layout");
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (motion->bytes > available-bytes) return geometry_limit(conversion,source,"channels","HAnim layout exceeds the composition animation limit");
    status = motion_frame_data(motion,data != NULL ? data->value.numbers : NULL,length);
    if (status != SULFUR_STATUS_SUCCESS) return invalid_field(conversion,source,"values","Invalid HAnim frame data or cardinality");
    motion->duration = duration != NULL ? duration->value.numbers[0] : .1;
    const int32_t loa = motion_integer(document,id,"loa",-1);
    if (!(motion->duration > 0) || loa < -1 || loa > 4) return invalid_field(conversion,source,
        loa < -1 || loa > 4 ? "loa" : "frameDuration","Invalid HAnim articulation level or frame duration");
    motion->loa = loa;
    if (length != 0) {
        motion->values = malloc(length*sizeof(*motion->values));
        if (motion->values == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        memcpy(motion->values,data->value.numbers,length*sizeof(*motion->values));
    }
    motion->enabled_count = (uint32_t)(flags < motion->channel_count ? flags : motion->channel_count);
    if (motion->enabled_count != 0) {
        motion->enabled_channels = malloc(motion->enabled_count*sizeof(*motion->enabled_channels));
        if (motion->enabled_channels == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        memcpy(motion->enabled_channels,mask->value.booleans,motion->enabled_count*sizeof(*motion->enabled_channels));
    }
    motion->enabled = document_boolean(conversion,source,"enabled");
    motion->loop = loop != NULL && loop->value.boolean;
    motion->start = motion_integer(document,id,"startFrame",0);
    motion->end = motion_integer(document,id,"endFrame",motion->frame_count != 0 ? (int32_t)motion->frame_count-1 : 0);
    motion->frame = motion_integer(document,id,"frameIndex",0);
    motion->authored_frame = sulfur_x3d_find_field(document,id,"frameIndex") != NULL;
    motion->increment = motion_integer(document,id,"frameIncrement",1);
    motion->bytes += bytes;
    conversion->composition->interpolator_bytes += motion->bytes;
    return SULFUR_STATUS_SUCCESS;
}

static void release_script_sources(x3d_script_source *source)
{
    while (source != NULL) {
        x3d_script_source *next = source->next;
        free(source->code);
        free(source->file);
        free(source->origin);
        free(source);
        source = next;
    }
}

static void x3d_routes_destroy(sulfur_x3d *model)
{
    for (uint32_t i = 0; i < model->route_count; ++i) {
        const sulfur_x3d_route_info *info = &model->routes[i].info;
        free((void *)info->from_node);
        free((void *)info->from_field);
        free((void *)info->to_node);
        free((void *)info->to_field);
    }
    for (uint32_t i = 0; i < model->node_count; ++i) {
        free(model->route_nodes[i].targets);
        free(model->route_nodes[i].sequence[0]);
        free(model->route_nodes[i].sequence[1]);
        free(model->route_nodes[i].morph_channels);
        free(model->route_nodes[i].target_deformations);
        free(model->route_nodes[i].displacer_indices);
        free(model->route_nodes[i].displacements);
        release_motion(model->route_nodes[i].motion);
        free(model->route_nodes[i].target_meshes);
        free(model->route_nodes[i].node_type);
        release_script_sources(model->route_nodes[i].script_source);
        free(model->route_nodes[i].sensor);
        free(model->route_nodes[i].inline_urls);
        free(model->route_nodes[i].inline_source);
        free(model->route_nodes[i].inline_ancestors);
    }
    free(model->route_nodes);
    for (uint32_t i = 0; i < model->motion_count; ++i) {
        struct x3d_motion_association *motion = &model->motions[i];
        for (uint32_t j = 0; j < motion->joint_count; ++j) free(motion->joints[j].name);
        free(motion->joints);
    }
    free(model->motions);
    for (uint32_t i = 0; i < model->name_count; ++i) {
        free((void *)model->names[i].info.name);
        free((void *)model->names[i].info.node_name);
        free((void *)model->names[i].info.inline_name);
    }
    free(model->names);
    free(model->proto_routes);
    free(model->scope_inlines);
    free(model->definition_refs);
    free(model->route_fields);
    free(model->routes);
}

static bool grouping_node(const char *name)
{
    return token_in("Group Transform Switch LOD Billboard Collision Anchor HAnimJoint HAnimSegment HAnimSite",name);
}

static enum x3d_route_node_kind route_node_kind(const sulfur_x3d_node *node)
{
    const char *name = node->type;
    if (x3d_interpolator_type(name) != NULL) return ROUTE_INTERPOLATOR;
    if (authored_light_type(node) != SULFUR_LIGHT_UNSUPPORTED) return ROUTE_LIGHT;
    if (strcmp(name,"TimeSensor") == 0) return ROUTE_TIMER;
    if (strcmp(name,"AcousticProperties") == 0) return ROUTE_ACOUSTIC;
    if (audio_source_node(name)) return ROUTE_AUDIO_CLIP;
    if (audio_processor_kind(name) != 0) return ROUTE_AUDIO_PROCESSOR;
    if (audio_group_node(name)) return ROUTE_SOUND;
    if (x3d_sensor_kind(name) != SENSOR_NONE) return ROUTE_SENSOR;
    if (strcmp(name,"BooleanFilter") == 0) return ROUTE_BOOLEAN_FILTER;
    if (strcmp(name,"TimeTrigger") == 0) return ROUTE_TIME_TRIGGER;
    if (strcmp(name,"BooleanTrigger") == 0) return ROUTE_BOOLEAN_TRIGGER;
    if (strcmp(name,"IntegerTrigger") == 0) return ROUTE_INTEGER_TRIGGER;
    if (strcmp(name,"IntegerSequencer") == 0) return ROUTE_INTEGER_SEQUENCE;
    if (strcmp(name,"Transform") == 0 || hanim_transform(name)) return ROUTE_TRANSFORM;
    if (strcmp(name,"Material") == 0 || strcmp(name,"PhysicalMaterial") == 0 || strcmp(name,"UnlitMaterial") == 0)
        return ROUTE_MATERIAL;
    if (strcmp(name,"TextureTransform") == 0) return ROUTE_TEXTURE;
    if (strcmp(name,"ImageTexture") == 0) return ROUTE_IMAGE;
    if (strcmp(name,"Viewpoint") == 0 || strcmp(name,"OrthoViewpoint") == 0) return ROUTE_VIEW;
    if (strcmp(name,"NavigationInfo") == 0) return ROUTE_NAVIGATION;
    if (strcmp(name,"Background") == 0 || strcmp(name,"TextureBackground") == 0) return ROUTE_BACKGROUND;
    if (strcmp(name,"Fog") == 0 || strcmp(name,"LocalFog") == 0) return ROUTE_FOG;
    if (strcmp(name,"Switch") == 0) return ROUTE_SWITCH;
    if (token_in("Coordinate CoordinateDouble",name)) return ROUTE_COORDINATE;
    if (strcmp(name,"Normal") == 0) return ROUTE_NORMAL;
    if (strcmp(name,"Inline") == 0) return ROUTE_INLINE;
    if (strcmp(name,"ProtoInstance") == 0) return ROUTE_PROTOTYPE;
    if (strcmp(name,"Script") == 0) return ROUTE_SCRIPT;
    if (strcmp(name,"HAnimDisplacer") == 0) return ROUTE_DISPLACER;
    if (strcmp(name,"HAnimMotion") == 0) return ROUTE_MOTION;
    if (strcmp(name,"Extrusion") == 0) return ROUTE_EXTRUSION;
    if (strcmp(name,"ElevationGrid") == 0) return ROUTE_ELEVATION;
    if (strcmp(name,"Text") == 0) return ROUTE_TEXT;
    if (token_in("IndexedFaceSet IndexedLineSet IndexedTriangleFanSet IndexedTriangleStripSet",name)) return ROUTE_INDEX;
    if (grouping_node(name)) return ROUTE_GROUP;
    return ROUTE_NONE;
}

static bool route_field_supported(enum x3d_route_node_kind kind, const sulfur_x3d_field_definition *field)
{
    const char *name = field->name;
    switch (kind) {
    case ROUTE_PROTOTYPE:
    case ROUTE_SCRIPT:
        return field->access != SULFUR_X3D_INITIALIZE_ONLY;
    case ROUTE_DISPLACER:
        return token_in("weight coordIndex displacements",name);
    case ROUTE_EXTRUSION:
        return token_in("set_crossSection set_spine set_scale set_orientation",name);
    case ROUTE_ELEVATION:
        return strcmp(name,"set_height") == 0;
    case ROUTE_INDEX:
        return field->access == SULFUR_X3D_INPUT_ONLY && token_in("set_coordIndex set_index",name);
    case ROUTE_TEXT:
        return strcmp(name,"string") == 0;
    case ROUTE_MOTION:
        return field->type != SULFUR_X3D_SFNODE;
    case ROUTE_GROUP:
        return token_in("addChildren removeChildren children visible axisOfRotation",name);
    case ROUTE_INLINE:
        return token_in("load url autoRefresh autoRefreshTimeLimit",name);
    case ROUTE_SENSOR: case ROUTE_BOOLEAN_FILTER: case ROUTE_TIME_TRIGGER:
    case ROUTE_BOOLEAN_TRIGGER: case ROUTE_INTEGER_TRIGGER: case ROUTE_INTEGER_SEQUENCE:
        return true;
    case ROUTE_TIMER:
        return strcmp(name,"description") != 0;
    case ROUTE_AUDIO_CLIP:
        return token_in("loop pitch speed playbackRate detune frequency periodicWave position orientation trackCurrentView dopplerEnabled startTime stopTime "
            "pauseTime resumeTime gain enabled streamIdentifier buffer url duration_changed bufferDuration bufferLength channelCount elapsedTime isActive isPaused",name);
    case ROUTE_ACOUSTIC:
        return token_in("enabled absorption diffuse refraction specular",name);
    case ROUTE_AUDIO_PROCESSOR:
        return token_in("gain enabled channelCountMode channelInterpretation channelSelection delayTime frequency "
            "detune qualityFactor type startTime stopTime pauseTime resumeTime channelCount isActive isPaused elapsedTime "
            "threshold knee ratio attack release reduction fftSize minDecibels maxDecibels smoothingTimeConstant oversample streamIdentifier children",name);
    case ROUTE_SOUND:
        return token_in("direction intensity location maxBack maxFront minBack minFront gain enabled coneInnerAngle "
            "coneOuterAngle coneOuterGain referenceDistance maxDistance rolloffFactor channelCount isActive children priority dopplerEnabled spatialize",name);
    case ROUTE_INTERPOLATOR:
        return token_in("set_fraction key keyValue value_changed modifiedFraction_changed position_changed normal_changed",name);
    case ROUTE_TRANSFORM:
        return token_in("addChildren removeChildren children visible translation rotation center scale scaleOrientation motionsEnabled",name);
    case ROUTE_MATERIAL:
        return token_in("diffuseColor baseColor emissiveColor transparency shininess metallic roughness",name);
    case ROUTE_LIGHT:
        return token_in("color intensity on direction location",name);
    case ROUTE_IMAGE:
        return strcmp(name,"url") == 0;
    case ROUTE_TEXTURE:
        return token_in("translation rotation scale center",name);
    case ROUTE_VIEW:
        return token_in("set_bind isBound bindTime position orientation fieldOfView",name) && field->type != SULFUR_X3D_MFFLOAT;
    case ROUTE_NAVIGATION:
        return token_in("set_bind isBound bindTime speed visibilityLimit headlight avatarSize transitionTime",name);
    case ROUTE_BACKGROUND:
        return token_in("set_bind isBound bindTime transparency skyColor skyAngle groundColor groundAngle",name);
    case ROUTE_FOG:
        return token_in("set_bind isBound bindTime color visibilityRange enabled fogType",name);
    case ROUTE_SWITCH:
        return field->type == SULFUR_X3D_MFNODE || strcmp(name,"whichChoice") == 0;
    case ROUTE_COORDINATE:
        return strcmp(name,"point") == 0;
    case ROUTE_NORMAL:
        return strcmp(name,"vector") == 0;
    default:
        return false;
    }
}

static void *grow_routes(void *storage, uint32_t count, uint32_t *capacity, size_t width)
{
    if (count < *capacity) {
        return storage;
    }
    const uint32_t next = *capacity == 0 ? 16 : *capacity*2;
    void *grown = realloc(storage,next*width);
    if (grown != NULL) {
        *capacity = next;
    }
    return grown;
}

static bool matches_route_target(const sulfur_x3d *model, const sulfur_x3d_node *node,
    enum x3d_route_node_kind kind, const struct x3d_binding *candidate)
{
    const sulfur_x3d_binding *binding = &candidate->published;
    if (binding->definition == UINT32_MAX) return false;
    if (kind == ROUTE_IMAGE && candidate->background != NULL) {
        const sulfur_texture_resource *texture = &model->bindings[node->id].image_binding;
        for (size_t face = 0; face < SULFUR_ENVIRONMENT_FACE_COUNT; ++face) {
            if (candidate->background->textures[face] == texture) return true;
        }
    }
    if (binding->mesh == UINT32_MAX) return false;
    switch (kind) {
    case ROUTE_ACOUSTIC:
        return binding->appearance < model->binding_count && model->bindings[binding->appearance].acoustic_source == node->id;
    case ROUTE_MATERIAL:
        return binding->appearance < model->binding_count && model->bindings[binding->appearance].source_material == node->id;
    case ROUTE_IMAGE: {
        const sulfur_texture_resource *texture = &model->bindings[node->id].image_binding;
        if (binding->appearance < model->binding_count &&
            model->bindings[binding->appearance].texture.texture == texture) return true;
        const uint32_t sides[] = {binding->material,binding->back_material};
        for (size_t side = 0; side < sizeof(sides)/sizeof(*sides); ++side) {
            if (sides[side] >= model->asset->material_count) continue;
            const sulfur_mesh_material *material = &model->asset->materials[sides[side]];
            const sulfur_mesh_map *maps[] = {&material->diffuse_map,&material->ambient_map,&material->specular_map,
                &material->shininess_map,&material->emissive_map,&material->normal_map,&material->pbr.normal_map,
                &material->pbr.occlusion_map,&material->pbr.metallic_map,&material->pbr.roughness_map};
            for (size_t i = 0; i < sizeof(maps)/sizeof(*maps); ++i) {
                if (maps[i]->texture == texture) return true;
            }
        }
        return false;
    }
    case ROUTE_TEXTURE:
        return binding->texture_transform == node->id;
    case ROUTE_COORDINATE:
        return candidate->deformation == NULL && binding->coord == node->id;
    case ROUTE_NORMAL:
        return candidate->deformation == NULL && binding->normal == node->id;
    case ROUTE_INDEX:
        return candidate->deformation == NULL && candidate->shape_geometry != NULL &&
            (candidate->shape_geometry->script_geometry || candidate->shape_geometry->animated_polygon) &&
            model->bindings[node->id].geometry == candidate->shape_geometry;
    case ROUTE_TEXT:
        return candidate->shape_geometry != NULL && candidate->shape_geometry->routed_text &&
            model->bindings[node->id].geometry == candidate->shape_geometry;
    case ROUTE_EXTRUSION:
        return candidate->shape_geometry != NULL && candidate->shape_geometry->extrusion != NULL &&
            model->bindings[node->id].geometry == candidate->shape_geometry;
    default:
        return false;
    }
}

static sulfur_status prepare_sensor_config(struct conversion *conversion,const struct inline_instance *scope,
    const sulfur_x3d_node *node,struct x3d_route_node *record)
{
    const enum x3d_sensor_kind kind = x3d_sensor_kind(node->type);
    struct x3d_sensor_config *config = calloc(1,sizeof(*config));
    if (config == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    record->sensor = config;
    *config = (struct x3d_sensor_config){.kind = kind,.target = UINT32_MAX,.axis = {0,0,0,1},
        .orientation = {0,0,0,1},.enabled = document_boolean(conversion,node,"enabled"),
        .auto_offset = document_boolean(conversion,node,"autoOffset"),
        .deletion_allowed = document_boolean(conversion,node,"deletionAllowed"),
        .center = transform_vector(conversion,node,"center",(sulfur_vec3d){0}),
        .size = transform_vector(conversion,node,"size",(sulfur_vec3d){0})};
    const sulfur_x3d_field *description = sulfur_x3d_find_field(conversion->document,node->id,"description");
    if (description != NULL) copy_sensor_text(config->description,sizeof(config->description),description->value.strings[0]);
    if (config->size.x < 0 || config->size.y < 0 || config->size.z < 0) {
        return invalid_field(conversion,node,"size","Sensor size components must be nonnegative");
    }
    if (kind == SENSOR_PLANE) {
        config->offset = transform_vector(conversion,node,"offset",(sulfur_vec3d){0});
        const sulfur_x3d_field *minimum = sulfur_x3d_find_field(conversion->document,node->id,"minPosition");
        const sulfur_x3d_field *maximum = sulfur_x3d_find_field(conversion->document,node->id,"maxPosition");
        if (minimum != NULL) config->minimum = (sulfur_vec2d){minimum->value.numbers[0],minimum->value.numbers[1]};
        config->maximum = maximum != NULL ? (sulfur_vec2d){maximum->value.numbers[0],maximum->value.numbers[1]} :
            (sulfur_vec2d){-1,-1};
    } else if (kind == SENSOR_CYLINDER) {
        config->disk_angle = document_number(conversion,node,"diskAngle",.2617994f)*record->angle_unit;
        if (sulfur_x3d_find_field(conversion->document,node->id,"diskAngle") == NULL) config->disk_angle = .2617993877991494;
        config->minimum_angle = document_number(conversion,node,"minAngle",0)*record->angle_unit;
        config->maximum_angle = document_number(conversion,node,"maxAngle",-1)*record->angle_unit;
        config->angle = document_number(conversion,node,"offset",0)*record->angle_unit;
        if (config->disk_angle < 0 || config->disk_angle > .5*acos(-1.0)+1e-7) {
            return invalid_field(conversion,node,"diskAngle","Disk angle must be between zero and pi/2");
        }
    } else if (kind == SENSOR_TRANSFORM) {
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(conversion->document,node->first_child); child != NULL;
            child = sulfur_x3d_get_node(conversion->document,child->next_sibling)) {
            if (child->container_field == NULL || strcmp(child->container_field,"targetObject") != 0) continue;
            const uint32_t id = child->use != NULL ? child->use_target : child->id;
            const sulfur_x3d_node *target = sulfur_x3d_get_node(conversion->document,id);
            if (target != NULL && token_in("Shape Group Transform Switch Collision LOD Billboard",target->type) &&
                id < scope->model->binding_count && scope->model->bindings[id].published.definition != UINT32_MAX) {
                config->target = scope->definitions[scope->model->bindings[id].published.definition];
            } else {
                conversion_warning(conversion,child,"containerField", "TransformSensor target must reference a placed grouping or shape node",
                SULFUR_X3D_DIAGNOSTIC_REFERENCE, false);
            }
            break;
        }
    }
    if (kind == SENSOR_PLANE || kind == SENSOR_CYLINDER) {
        return transform_rotation(conversion,node,"axisRotation",&config->axis);
    }
    return kind == SENSOR_SPHERE ? transform_rotation(conversion,node,"offset",&config->orientation) : SULFUR_STATUS_SUCCESS;
}

static sulfur_status prepare_anchor_config(struct conversion *conversion,const sulfur_x3d_node *node,
    struct x3d_route_node *record)
{
    const sulfur_x3d_field *url = sulfur_x3d_find_field(conversion->document,node->id,"url");
    const sulfur_x3d_field *parameter = sulfur_x3d_find_field(conversion->document,node->id,"parameter");
    const sulfur_x3d_field *description = sulfur_x3d_find_field(conversion->document,node->id,"description");
    const char *source = x3d_document_url_source(conversion->document,node->id,"url",NULL);
    const size_t url_count = url != NULL ? url->count : 0, parameter_count = parameter != NULL ? parameter->count : 0;
    size_t bytes = sizeof(struct x3d_sensor_config)+(url_count+parameter_count)*sizeof(char *)+
        (source != NULL ? strlen(source)+1 : 0);
    for (size_t i = 0; i < url_count; ++i) bytes += strlen(url->value.strings[i])+1;
    for (size_t i = 0; i < parameter_count; ++i) bytes += strlen(parameter->value.strings[i])+1;
    struct x3d_sensor_config *config = calloc(1,bytes);
    if (config == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    record->sensor = config;
    *config = (struct x3d_sensor_config){.kind = SENSOR_ANCHOR,.target = UINT32_MAX,.axis = {0,0,0,1},
        .orientation = {0,0,0,1},.enabled = true,.anchor_url_count = url_count,.anchor_parameter_count = parameter_count};
    if (description != NULL) copy_sensor_text(config->description,sizeof(config->description),description->value.strings[0]);
    const char **strings = (const char **)(config+1);
    char *text = (char *)(strings+url_count+parameter_count);
    for (size_t i = 0; i < url_count+parameter_count; ++i) {
        const char *value = i < url_count ? url->value.strings[i] : parameter->value.strings[i-url_count];
        const size_t length = strlen(value)+1;
        strings[i] = memcpy(text,value,length);
        text += length;
    }
    if (source != NULL) config->anchor_source = memcpy(text,source,strlen(source)+1);
    config->anchor_urls = strings;
    config->anchor_parameters = strings+url_count;
    return SULFUR_STATUS_SUCCESS;
}

static const char *inline_ecmascript(const char *url)
{
    while (isspace((unsigned char)*url)) ++url;
    static const char *const prefixes[] = {"ecmascript:","javascript:","vrmlscript:"};
    for (size_t i = 0; i < sizeof(prefixes)/sizeof(*prefixes); ++i) {
        const size_t length = strlen(prefixes[i]);
        if (strncasecmp(url,prefixes[i],length) == 0) return url+length;
    }
    return NULL;
}

static bool other_script_language(const char *url)
{
    while (isspace((unsigned char)*url)) ++url;
    const char *const schemes[] = {"java:","python:","wasm:","scheme:"};
    for (size_t i = 0; i < sizeof(schemes)/sizeof(*schemes); ++i)
        if (strncasecmp(url,schemes[i],strlen(schemes[i])) == 0) return true;
    const size_t length = strcspn(url,"?#");
    const char *const suffixes[] = {".class",".jar",".java",".py",".wasm",".scm"};
    for (size_t i = 0; i < sizeof(suffixes)/sizeof(*suffixes); ++i) {
        const size_t suffix = strlen(suffixes[i]);
        if (length >= suffix && strncasecmp(url+length-suffix,suffixes[i],suffix) == 0) return true;
    }
    return false;
}

enum { MAX_SCRIPT_BYTES = 8U << 20, MAX_SCRIPT_SOURCE = SULFUR_SANDBOX_PACKET_BYTES - 2048U };

static sulfur_status copy_script_source(size_t *retained,x3d_script_source **slot,
    const char *body,size_t length,const char *name,bool external,const char *origin)
{
    const size_t origin_bytes = origin != NULL ? strlen(origin)+1 : 0;
    if (origin_bytes > MAX_SCRIPT_BYTES) return SULFUR_STATUS_INVALID_RANGE;
    const size_t bytes = length+strlen(name)+2+sizeof(x3d_script_source)+origin_bytes;
    if (length > MAX_SCRIPT_SOURCE || bytes > MAX_SCRIPT_BYTES-*retained) return SULFUR_STATUS_INVALID_RANGE;
    x3d_script_source *script = calloc(1,sizeof(*script));
    if (script == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    script->code = strndup(body,length);
    script->file = strdup(name);
    script->external = external;
    script->origin = origin != NULL ? strdup(origin) : NULL;
    if (script->code == NULL || script->file == NULL || (origin != NULL && script->origin == NULL)) {
        free(script->code);
        free(script->file);
        free(script->origin);
        free(script);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *slot = script;
    *retained += bytes;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status prepare_script_source(struct conversion *conversion, const sulfur_x3d_node *source,
    struct x3d_route_node *record)
{
    const sulfur_x3d_field *urls = sulfur_x3d_find_field(conversion->document,source->id,"url");
    const char *document = x3d_document_node_source(conversion->document,source->id);
    const char *base = document != NULL && strlen(document) < 1024 ? document : "X3D Script";
    record->script_document = conversion->document;
    record->script_load = record->major < 4 || document_boolean(conversion,source,"load");
    if (!record->script_load && urls != NULL && urls->count != 0) return SULFUR_STATUS_SUCCESS;
    x3d_script_source **next = &record->script_source;
    sulfur_x3d_document_diagnostic attempts[8];
    size_t attempt_count = 0;
    size_t kept = 0;
    bool other_language = false;
    sulfur_status retrieval = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0; urls != NULL && i < urls->count && kept < 8; ++i) {
        const char *reference = urls->value.strings[i];
        const char *body = inline_ecmascript(reference);
        const bool external = body == NULL;
        sulfur_asset_resource resource = {0};
        sulfur_asset_location location = {0};
        const char *name = base;
        size_t length = body != NULL ? strlen(body) : 0;
        if (body == NULL && other_script_language(reference)) {
            other_language = true;
            if (attempt_count < sizeof(attempts)/sizeof(*attempts)) {
                sulfur_x3d_document_diagnostic *attempt = &attempts[attempt_count++];
                conversion_diagnostic(attempt,SULFUR_X3D_DIAGNOSTIC_SCRIPT_LANGUAGE,source,"url",
                    "Skipped an unsupported Script language");
                diagnostic_source_at(attempt,conversion->document,source);
                resource_diagnostic_url(attempt,&location,reference);
            }
            continue;
        }
        if (body == NULL && *reference != '\0' && strpbrk(reference,"\r\n") == NULL) {
            const sulfur_status status = composition_resource(conversion,source,i,MAX_SCRIPT_SOURCE,&resource,&location);
            if (status != SULFUR_STATUS_SUCCESS) retrieval = status;
            if (status == SULFUR_STATUS_SUCCESS && resource.data != NULL && resource.size <= MAX_SCRIPT_SOURCE &&
                memchr(resource.data,0,resource.size) == NULL) {
                body = resource.data;
                length = resource.size;
                name = location.effective != NULL ? location.effective :
                    location.resolved != NULL ? location.resolved : reference;
            }
        }
        sulfur_status copied = SULFUR_STATUS_SUCCESS;
        if (body != NULL && length <= MAX_SCRIPT_SOURCE)
            copied = copy_script_source(&conversion->composition->script_bytes,next,body,length,strlen(name) < 1024 ? name : base,
                external,location.effective != NULL ? location.effective : location.resolved);
        if ((body == NULL || copied != SULFUR_STATUS_SUCCESS) && *reference != '\0' &&
            attempt_count < sizeof(attempts)/sizeof(*attempts)) {
            sulfur_x3d_document_diagnostic *attempt = &attempts[attempt_count++];
            const bool failed_retrieval = location.failure_reason[0] != '\0' || resource.data == NULL;
            conversion_diagnostic(attempt,copied == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
                failed_retrieval ? SULFUR_X3D_DIAGNOSTIC_IO : SULFUR_X3D_DIAGNOSTIC_RESOURCE_DECODING,
                source,"url",location.failure_reason[0] != '\0' ? location.failure_reason :
                    failed_retrieval ? "Script source could not be retrieved" : "Invalid or oversized ECMAScript source");
            diagnostic_source_at(attempt,conversion->document,source);
            resource_diagnostic_url(attempt,&location,reference);
        }
        if (resource.release != NULL) resource.release(resource.data,resource.user);
        if (copied == SULFUR_STATUS_ALLOCATION_FAILED) return copied;
        if (*next != NULL) {
            ++kept;
            next = &(*next)->next;
        }
    }
    if (source->text != NULL && strspn(source->text," \t\r\n") != strlen(source->text) &&
        strlen(source->text) <= MAX_SCRIPT_SOURCE) {
        const char *body = inline_ecmascript(source->text);
        if (body == NULL) body = source->text;
        const sulfur_status status = copy_script_source(&conversion->composition->script_bytes,next,body,strlen(body),base,false,NULL);
        if (status == SULFUR_STATUS_ALLOCATION_FAILED) return status;
    }
    for (size_t i = 0; i < attempt_count; ++i) {
        attempts[i].recovered = record->script_source != NULL;
        record_diagnostic(conversion->model,&attempts[i]);
    }
    if (record->script_source != NULL) return SULFUR_STATUS_SUCCESS;
    if (retrieval != SULFUR_STATUS_SUCCESS)
        conversion_warning(conversion,source,"url","Could not retrieve any ECMAScript URL alternative",
            SULFUR_X3D_DIAGNOSTIC_IO, false);
    else conversion_warning(conversion,source,"url",other_language ?
        "Script uses an unsupported language" : "Script has no available ECMAScript source",
        other_language ? SULFUR_X3D_DIAGNOSTIC_SCRIPT_LANGUAGE : SULFUR_X3D_DIAGNOSTIC_FIELD, false);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status prepare_route_field(struct conversion *conversion, const struct inline_instance *scope,
    const sulfur_x3d_node *source, enum x3d_route_node_kind kind, const sulfur_x3d_field_definition *field,
    uint32_t *out)
{
    sulfur_x3d *root = conversion->composition->root;
    const sulfur_x3d *model = scope->model;
    uint32_t node = 0;
    for (; node < root->node_count; ++node) {
        if (root->route_nodes[node].scope == scope->scope && root->route_nodes[node].document_node == source->id) {
            break;
        }
    }
    if (node == root->node_count) {
        void *grown = grow_routes(root->route_nodes,node,&root->node_capacity,sizeof(*root->route_nodes));
        if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        root->route_nodes = grown;
        struct x3d_route_node *record = &root->route_nodes[root->node_count++];
        const struct x3d_binding *binding = &model->bindings[source->id];
        *record = (struct x3d_route_node){.scope = scope->scope,.source = x3d_document_route_source(scope->document,source->id),
            .document = scope->document,
            .document_node = source->id,.kind = kind,
            .generated_mesh_index = UINT32_MAX,
            .definition = binding->published.definition == UINT32_MAX ? UINT32_MAX : scope->definitions[binding->published.definition],
            .first_field = UINT32_MAX,.interpolator = UINT32_MAX,.angle_unit = conversion->angle_unit,
            .binding = binding,.major = (unsigned)strtoul(sulfur_x3d_get_info(scope->document)->version,NULL,10),.texture = binding->uv_transform,.visible = true};
        record->node_type = strdup(source->type);
        if (record->node_type == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        if (kind == ROUTE_SCRIPT && conversion->composition->config->enable_scripts) {
            const sulfur_status status = prepare_script_source(conversion,source,record);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        if (kind == ROUTE_EXTRUSION || kind == ROUTE_ELEVATION || kind == ROUTE_INDEX || kind == ROUTE_TEXT) {
            record->generated_mesh = binding->geometry;
            record->generated_mesh_index = binding->published.mesh == UINT32_MAX ? UINT32_MAX :
                model->mesh_offset + binding->published.mesh;
        }
        if (kind == ROUTE_INTEGER_TRIGGER) {
            const sulfur_x3d_field *key = sulfur_x3d_find_field(scope->document,source->id,"integerKey");
            record->integer_key = key != NULL ? key->value.integers[0] : -1;
        } else if (kind == ROUTE_INTEGER_SEQUENCE) {
            const char *const names[] = {"key","keyValue"};
            for (unsigned i = 0; i < 2; ++i) {
                const sulfur_x3d_field *array = sulfur_x3d_find_field(scope->document,source->id,names[i]);
                if (array == NULL || array->count == 0) continue;
                record->sequence_count[i] = array->count;
                record->sequence[i] = malloc(array->count*sizeof(*record->sequence[i]));
                if (record->sequence[i] == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
                for (size_t j = 0; j < array->count; ++j) {
                    record->sequence[i][j] = i == 0 ? array->value.numbers[j] : array->value.integers[j];
                }
            }
            if (sulfur_animation_validate_integer_sequence(record->sequence[0],record->sequence_count[0],true) !=
                SULFUR_STATUS_SUCCESS)
                return invalid_field(conversion,source,"key","Sequencer keys must be nondecreasing");
            if (record->sequence_count[0] != record->sequence_count[1])
                return invalid_field(conversion,source,"keyValue","Sequencer requires one value per key");
        }
        if (kind == ROUTE_SENSOR) {
            const sulfur_status status = prepare_sensor_config(conversion,scope,source,record);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        if (strcmp(source->type,"Anchor") == 0) {
            const sulfur_status status = prepare_anchor_config(conversion,source,record);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        if (kind == ROUTE_INLINE) {
            enum { URL_LIST_LIMIT = 65536, URL_COUNT_LIMIT = 128 };
            const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document,source->id,"url");
            record->inline_url_count = field != NULL ? field->count : 0;
            if (record->inline_url_count > URL_COUNT_LIMIT) return SULFUR_STATUS_INVALID_RANGE;
            for (size_t i = 0; i < record->inline_url_count; ++i) {
                const size_t bytes = strlen(field->value.strings[i])+1;
                if (bytes > URL_LIST_LIMIT-record->inline_url_bytes) return SULFUR_STATUS_INVALID_RANGE;
                record->inline_url_bytes += bytes;
            }
            if (record->inline_url_bytes != 0) {
                record->inline_urls = malloc(record->inline_url_bytes);
                if (record->inline_urls == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
                char *destination = record->inline_urls;
                for (size_t i = 0; i < record->inline_url_count; ++i) {
                    const size_t bytes = strlen(field->value.strings[i])+1;
                    memcpy(destination,field->value.strings[i],bytes);
                    destination += bytes;
                }
            }
            const char *base = x3d_document_url_source(conversion->document,source->id,"url",NULL);
            record->inline_source = strdup(base != NULL ? base : "");
            if (record->inline_source == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            record->inline_depth = scope->depth+x3d_document_dependency_depth(scope->document,source->id);
            for (const struct inline_instance *ancestor = scope; ancestor != NULL; ancestor = ancestor->parent) {
                const char *source = sulfur_x3d_get_info(ancestor->document)->source;
                if (source != NULL && *source != '\0') {
                    const size_t bytes = strlen(source)+1;
                    if (bytes > URL_LIST_LIMIT-record->inline_ancestor_bytes) return SULFUR_STATUS_INVALID_RANGE;
                    char *names = realloc(record->inline_ancestors,record->inline_ancestor_bytes+bytes);
                    if (names == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
                    memcpy(names+record->inline_ancestor_bytes,source,bytes);
                    record->inline_ancestors = names;
                    record->inline_ancestor_bytes += bytes;
                }
            }
            record->inline_load = document_boolean(conversion,source,"load");
            record->inline_unit_meters = model->asset->unit_meters;
            if (scope->children != NULL && scope->children[source->id] != NULL) {
                record->inline_loaded = true;
                record->inline_preferred = scope->children[source->id]->candidate;
            } else if (record->inline_load && record->inline_url_count != 0) {
                record->inline_status = SULFUR_STATUS_TRANSFER_FAILED;
            }
            const sulfur_x3d_field *refresh = sulfur_x3d_find_field(conversion->document,source->id,"autoRefresh");
            const sulfur_x3d_field *limit = sulfur_x3d_find_field(conversion->document,source->id,"autoRefreshTimeLimit");
            record->refresh_interval = refresh != NULL ? refresh->value.numbers[0] : 0;
            record->refresh_limit = limit != NULL ? limit->value.numbers[0] : 3600;
        }
        if (kind == ROUTE_INTERPOLATOR && binding->interpolator != NULL) {
            record->interpolator = binding->interpolator->index;
            for (uint32_t i = 0; i < node; ++i) {
                if (root->route_nodes[i].binding != binding) continue;
                if (root->interpolator_count >= X3D_INTERPOLATOR_COUNT) return SULFUR_STATUS_INVALID_RANGE;
                struct x3d_interpolator *copy = malloc(sizeof(*copy));
                if (copy == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
                grown = realloc(root->interpolators,(root->interpolator_count+1)*sizeof(*root->interpolators));
                if (grown == NULL) {
                    free(copy);
                    return SULFUR_STATUS_ALLOCATION_FAILED;
                }
                root->interpolators = grown;
                *copy = *binding->interpolator;
                copy->index = root->interpolator_count;
                record->interpolator = copy->index;
                root->interpolators[root->interpolator_count++] = copy;
                break;
            }
        }
        if (kind == ROUTE_TRANSFORM || kind == ROUTE_VIEW) {
            record->transform = (sulfur_spatial_transform){
                .translation = transform_vector(conversion,source,kind == ROUTE_VIEW ? "position" : "translation",
                    kind == ROUTE_VIEW ? (sulfur_vec3d){0,0,10} : (sulfur_vec3d){0}),
                .center = transform_vector(conversion,source,"center",(sulfur_vec3d){0}),
                .scale = transform_vector(conversion,source,"scale",(sulfur_vec3d){1,1,1}),
                .rotation = {0,0,0,1}, .scale_orientation = {0,0,0,1},
            };
            const sulfur_status status = transform_rotation(conversion,source,kind == ROUTE_VIEW ? "orientation" : "rotation",
                &record->transform.rotation);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            if (kind == ROUTE_TRANSFORM) {
                const sulfur_status scale = transform_rotation(conversion,source,"scaleOrientation",&record->transform.scale_orientation);
                if (scale != SULFUR_STATUS_SUCCESS) return scale;
                const sulfur_x3d_field *visible = sulfur_x3d_find_field(scope->document,source->id,"visible");
                record->visible = (visible == NULL || visible->value.boolean) && !x3d_document_behavior_node(scope->document,source->id);
            }
        } else if (kind == ROUTE_MOTION) {
            const sulfur_status status = prepare_motion(conversion,source,&record->motion);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        } else if (kind == ROUTE_DISPLACER) {
            const sulfur_x3d_field *index = sulfur_x3d_find_field(scope->document,source->id,"coordIndex");
            const sulfur_x3d_field *offset = sulfur_x3d_find_field(scope->document,source->id,"displacements");
            if (index != NULL && index->count != 0) {
                record->displacer_index_count = index->count;
                record->displacer_indices = malloc(index->count*sizeof(*record->displacer_indices));
                if (record->displacer_indices == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
                memcpy(record->displacer_indices,index->value.integers,index->count*sizeof(*record->displacer_indices));
            }
            if (offset != NULL && offset->count != 0) {
                record->displacement_count = offset->count;
                record->displacements = malloc(offset->count*3*sizeof(*record->displacements));
                if (record->displacements == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
                memcpy(record->displacements,offset->value.numbers,offset->count*3*sizeof(*record->displacements));
            }
            for (uint32_t i = 0; i < model->binding_count; ++i) {
                const struct x3d_deformation *deform = model->bindings[i].deformation;
                for (uint32_t j = 0; deform != NULL && j < deform->morph_count; ++j) {
                    record->target_count += deform->sources[j] == source->id;
                }
            }
            if (record->target_count > X3D_ROUTE_TARGET_LIMIT-root->route_target_count) return SULFUR_STATUS_INVALID_RANGE;
            root->route_target_count += record->target_count;
            if (record->target_count != 0) {
                record->targets = malloc((size_t)record->target_count*sizeof(*record->targets));
                record->morph_channels = malloc((size_t)record->target_count*sizeof(*record->morph_channels));
                record->target_deformations = malloc((size_t)record->target_count*sizeof(*record->target_deformations));
                if (record->targets == NULL || record->morph_channels == NULL || record->target_deformations == NULL) {
                    return SULFUR_STATUS_ALLOCATION_FAILED;
                }
                uint32_t at = 0;
                for (uint32_t i = 0; i < model->binding_count; ++i) {
                    const struct x3d_binding *binding = &model->bindings[i];
                    const struct x3d_deformation *deform = binding->deformation;
                    for (uint32_t j = 0; deform != NULL && j < deform->morph_count; ++j) {
                        if (deform->sources[j] == source->id) {
                            record->targets[at] = scope->definitions[binding->published.definition];
                            record->target_deformations[at] = deform;
                            record->morph_channels[at++] = j;
                        }
                    }
                }
            }
        } else if (kind == ROUTE_MATERIAL || kind == ROUTE_TEXTURE || kind == ROUTE_IMAGE || kind == ROUTE_ACOUSTIC ||
            kind == ROUTE_COORDINATE || kind == ROUTE_NORMAL || kind == ROUTE_INDEX || kind == ROUTE_TEXT || kind == ROUTE_EXTRUSION) {
            if (kind == ROUTE_COORDINATE || kind == ROUTE_NORMAL) {
                const sulfur_x3d_field *authored = sulfur_x3d_find_field(scope->document,source->id,
                    kind == ROUTE_COORDINATE ? "point" : "vector");
                record->authored_count = authored != NULL ? (uint32_t)authored->count : 0;
            }
            for (uint32_t i = 0; i < model->binding_count; ++i) {
                record->target_count += matches_route_target(model,source,kind,&model->bindings[i]);
            }
            if (record->target_count > X3D_ROUTE_TARGET_LIMIT-root->route_target_count) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            root->route_target_count += record->target_count;
            if (record->target_count != 0) {
                record->targets = malloc(record->target_count*sizeof(*record->targets));
                if (record->targets == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
                if (kind == ROUTE_COORDINATE || kind == ROUTE_NORMAL || kind == ROUTE_INDEX || kind == ROUTE_TEXT ||
                    kind == ROUTE_EXTRUSION) {
                    record->target_meshes = calloc(record->target_count,sizeof(*record->target_meshes));
                    if (record->target_meshes == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
                }
                uint32_t at = 0;
                for (uint32_t i = 0; i < model->binding_count; ++i) {
                    const struct x3d_binding *candidate = &model->bindings[i];
                    if (matches_route_target(model,source,kind,candidate)) {
                        record->targets[at] = scope->definitions[candidate->published.definition];
                        if (record->target_meshes != NULL) {
                            for (const struct x3d_mesh *mesh = model->meshes; mesh != NULL; mesh = mesh->next) {
                                if (mesh->index == candidate->published.mesh) {
                                    record->target_meshes[at] = mesh;
                                    break;
                                }
                            }
                        }
                        ++at;
                    }
                }
            }
        }
    }
    if (field == NULL) {
        *out = node;
        return SULFUR_STATUS_SUCCESS;
    }
    struct x3d_route_node *record = &root->route_nodes[node];
    for (uint32_t i = record->first_field; i != UINT32_MAX; i = root->route_fields[i].next) {
        if (root->route_fields[i].definition == field) {
            *out = i;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    void *grown = grow_routes(root->route_fields,root->field_count,&root->field_capacity,sizeof(*root->route_fields));
    if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    root->route_fields = grown;
    *out = root->field_count++;
    root->route_fields[*out] = (struct x3d_route_field){field,node,record->first_field};
    record->first_field = *out;
    return SULFUR_STATUS_SUCCESS;
}

static const sulfur_x3d_node *script_reference(const sulfur_x3d_document *document,const sulfur_x3d_node *source,
    const sulfur_x3d_node *child)
{
    const sulfur_x3d_node *target = child->use != NULL ? sulfur_x3d_get_node(document,child->use_target) : child;
    return target != NULL && x3d_document_name_scope(document,target->id) == x3d_document_name_scope(document,source->id) ?
        target : NULL;
}

static sulfur_status prepare_script_references(struct conversion *conversion,const struct inline_instance *scope,
    const sulfur_x3d_node *source)
{
    for (const sulfur_x3d_node *field = sulfur_x3d_get_node(scope->document,source->first_child); field != NULL;
        field = sulfur_x3d_get_node(scope->document,field->next_sibling)) {
        if (strcmp(field->type,"field") != 0) continue;
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(scope->document,field->first_child); child != NULL;
            child = sulfur_x3d_get_node(scope->document,child->next_sibling)) {
            const sulfur_x3d_node *target = script_reference(scope->document,source,child);
            if (target == NULL) continue;
            const struct x3d_binding *binding = &scope->model->bindings[target->id];
            const enum x3d_route_node_kind kind = route_node_kind(target);
            if (kind == ROUTE_INTERPOLATOR ? binding->interpolator == NULL :
                binding->published.definition == UINT32_MAX ||
                (kind != ROUTE_TRANSFORM && kind != ROUTE_GROUP && kind != ROUTE_SWITCH)) continue;
            size_t count;
            const sulfur_x3d_field_definition *fields = sulfur_x3d_get_field_definitions(target->type,&count);
            uint32_t ready;
            sulfur_status status = prepare_route_field(conversion,scope,target,kind,NULL,&ready);
            for (size_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
                if (route_field_supported(kind,&fields[i]) && fields[i].access != SULFUR_X3D_INITIALIZE_ONLY)
                    status = prepare_route_field(conversion,scope,target,kind,&fields[i],&ready);
            }
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool scene_statement(const sulfur_x3d_document *document,const sulfur_x3d_node *node)
{
    for (const sulfur_x3d_node *parent = sulfur_x3d_get_node(document,node->parent); parent != NULL;
        parent = sulfur_x3d_get_node(document,parent->parent)) {
        if (token_in("ProtoDeclare Script",parent->type)) return false;
    }
    return true;
}

static uint32_t find_name(const sulfur_x3d *model,uint32_t scope,uint32_t name_scope,const char *name,bool imported)
{
    for (uint32_t i = 0; i < model->name_count; ++i) {
        const sulfur_x3d_name_info *entry = &model->names[i].info;
        if (entry->scope == scope && model->names[i].name_scope == name_scope &&
            (entry->inline_name != NULL) == imported && strcmp(entry->name,name) == 0) return i;
    }
    return UINT32_MAX;
}

static bool route_access(const sulfur_x3d_field_definition *field,bool output)
{
    return field->access == SULFUR_X3D_INPUT_OUTPUT ||
        field->access == (output ? SULFUR_X3D_OUTPUT_ONLY : SULFUR_X3D_INPUT_ONLY);
}

static bool route_alias(const sulfur_x3d_field_definition *field,const char *name,bool output)
{
    if (field->access != SULFUR_X3D_INPUT_OUTPUT) return false;
    if (!output) return strncmp(name,"set_",4) == 0 && strcmp(name+4,field->name) == 0;
    const size_t length = strlen(field->name);
    return strncmp(name,field->name,length) == 0 && strcmp(name+length,"_changed") == 0;
}

static const sulfur_x3d_field_definition *resolve_route_field(const sulfur_x3d_document *document,
    const sulfur_x3d_node *node,const char *name,unsigned major,bool output)
{
    if (strcmp(node->type,"ProtoInstance") != 0 && strcmp(node->type,"Script") != 0)
        return sulfur_x3d_resolve_event_field(node->type,name,major,output);
    if (strcmp(node->type,"Script") == 0) {
        const sulfur_x3d_field_definition *builtin = sulfur_x3d_resolve_event_field(node->type,name,major,output);
        if (builtin != NULL && strcmp(builtin->name,"url") == 0) return builtin;
    }
    size_t count;
    const sulfur_x3d_field_definition *fields = x3d_document_proto_fields(document,node->id,&count);
    const sulfur_x3d_field_definition *alias = NULL;
    for (size_t i = 0; i < count; ++i) {
        if (strcmp(fields[i].name,name) == 0) return route_access(&fields[i],output) ? &fields[i] : NULL;
        if (route_alias(&fields[i],name,output)) alias = &fields[i];
    }
    return alias;
}

static sulfur_status prepare_names(struct conversion *conversion,const struct inline_instance *scope)
{
    sulfur_x3d *root = conversion->composition->root;
    const sulfur_x3d_document *document = scope->document;
    const uint32_t nodes = sulfur_x3d_get_info(document)->node_count;
    for (uint32_t i = 0; i < nodes; ++i) {
        const sulfur_x3d_node *statement = sulfur_x3d_get_node(document,i);
        const bool imported = strcmp(statement->type,"IMPORT") == 0;
        if (!imported && strcmp(statement->type,"EXPORT") != 0) continue;
        if (root->name_count == X3D_ROUTE_LIMIT) return SULFUR_STATUS_INVALID_RANGE;
        struct x3d_name_binding *grown = grow_routes(root->names,root->name_count,&root->name_capacity,sizeof(*grown));
        if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        root->names = grown;
        const char *field = imported ? "importedDEF" : "localDEF";
        const sulfur_x3d_field *local = sulfur_x3d_find_field(document,i,field);
        const sulfur_x3d_field *legacy = imported ? sulfur_x3d_find_field(document,i,"exportedDEF") : NULL;
        const sulfur_x3d_field *inline_field = imported ? sulfur_x3d_find_field(document,i,"inlineDEF") : NULL;
        const sulfur_x3d_field *alias = sulfur_x3d_find_field(document,i,"AS");
        const char *node_name = local != NULL ? local->raw : legacy != NULL ? legacy->raw : "";
        const char *name = alias != NULL ? alias->raw : node_name;
        const uint32_t name_scope = x3d_document_name_scope(document,i);
        const uint32_t previous = find_name(root,scope->scope,name_scope,name,imported);
        struct x3d_name_binding *binding = &root->names[root->name_count++];
        *binding = (struct x3d_name_binding){.info = {.scope = scope->scope,.source_node = i,
            .status = SULFUR_X3D_NAME_INVALID,.target = {UINT32_MAX,UINT32_MAX}},.node = UINT32_MAX,.name_scope = name_scope};
        sulfur_x3d_name_info *info = &binding->info;
        info->node_name = strdup(node_name);
        info->name = strdup(name);
        if (imported) info->inline_name = strdup(inline_field != NULL ? inline_field->raw : "");
        if (info->node_name == NULL || info->name == NULL || (imported && info->inline_name == NULL)) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        const sulfur_x3d_node *target = x3d_document_find_def(document,i,imported ? info->inline_name : node_name);
        const char *reason = NULL;
        if (!scene_statement(document,statement) || (!imported && name_scope != 0)) reason = imported ?
            "IMPORT outside a supported ROUTE scope" : "EXPORT is prohibited inside prototypes and Script";
        else if (*node_name == '\0' || (local != NULL && legacy != NULL)) reason = "Declaration requires one node name";
        else if (previous != UINT32_MAX) reason = imported ? "Duplicate IMPORT name" : "Duplicate EXPORT name";
        else if (imported && x3d_document_find_def(document,i,name) != NULL) reason = "IMPORT name conflicts with a local DEF";
        else if (imported && (target == NULL || (name_scope == 0 && target->id >= i) || strcmp(target->type,"Inline") != 0 ||
            scope->model->bindings[target->id].published.definition == UINT32_MAX)) {
            field = "inlineDEF";
            reason = "IMPORT requires a preceding local Inline DEF";
        } else if (!imported && (target == NULL || !scene_statement(document,target))) {
            reason = "EXPORT requires a local DEF and cannot re-export an imported node";
        }
        if (reason != NULL) {
            conversion_diagnostic(&info->diagnostic,SULFUR_X3D_DIAGNOSTIC_REFERENCE,statement,field,reason);
            diagnostic_source(&info->diagnostic,document);
            conversion_warning(conversion,statement,field,reason,SULFUR_X3D_DIAGNOSTIC_REFERENCE, false);
            continue;
        }
        const enum x3d_route_node_kind kind = route_node_kind(target);
        sulfur_status status = prepare_route_field(conversion,scope,target,kind,NULL,&binding->node);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        info->status = imported ? SULFUR_X3D_NAME_PENDING : SULFUR_X3D_NAME_RESOLVED;
        if (!imported) info->target = (sulfur_x3d_node_ref){scope->scope,x3d_document_route_source(document,target->id)};
        conversion_diagnostic(&info->diagnostic,SULFUR_X3D_DIAGNOSTIC_NONE,statement,NULL,"");
        diagnostic_source(&info->diagnostic,document);
        size_t field_count;
        const sulfur_x3d_field_definition *fields = kind == ROUTE_PROTOTYPE ?
            x3d_document_proto_fields(document,target->id,&field_count) : sulfur_x3d_get_field_definitions(target->type,&field_count);
        const unsigned major = root->route_nodes[binding->node].major;
        for (size_t f = 0; !imported && f < field_count && status == SULFUR_STATUS_SUCCESS; ++f) {
            const sulfur_x3d_field_definition *definition = &fields[f];
            uint32_t index;
            if (definition->access != SULFUR_X3D_INITIALIZE_ONLY && major >= definition->minimum_major &&
                route_field_supported(kind,definition)) {
                status = prepare_route_field(conversion,scope,target,kind,definition,&index);
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status collect_motion_joints(struct conversion *conversion,const struct inline_instance *scope,
    struct x3d_motion_association *association,uint32_t definition)
{
    const sulfur_scene *scene = scope->model->scene;
    const sulfur_scene_node *joint = sulfur_scene_get_definition(scene,definition);
    if (joint == NULL || !joint->joint) return SULFUR_STATUS_SUCCESS;
    if (association->joint_count == X3D_MOTION_GROUPS) return SULFUR_STATUS_INVALID_RANGE;
    const size_t bytes = 2*sizeof(*association->joints)+strlen(joint->name)+1;
    if (bytes > X3D_INTERPOLATOR_BYTES-conversion->composition->interpolator_bytes) return SULFUR_STATUS_INVALID_RANGE;
    const sulfur_x3d_node *source = sulfur_x3d_get_node(scope->document,(uint32_t)joint->id);
    uint32_t route;
    sulfur_status status = prepare_route_field(conversion,scope,source,ROUTE_TRANSFORM,NULL,&route);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    void *grown = grow(association->joints,association->joint_count,&association->joint_capacity,sizeof(*association->joints));
    if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    association->joints = grown;
    char *name = strdup(joint->name);
    if (name == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    association->joints[association->joint_count++] = (struct x3d_motion_joint){name,route};
    conversion->composition->interpolator_bytes += bytes;
    uint32_t count;
    const uint32_t *children = sulfur_scene_get_definition_children(scene,definition,&count);
    for (uint32_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = collect_motion_joints(conversion,scope,association,children[i]);
    }
    return status;
}

static int compare_motion_joints(const void *left,const void *right)
{
    return strcmp(((const struct x3d_motion_joint *)left)->name,((const struct x3d_motion_joint *)right)->name);
}

static uint32_t motion_joint(const struct x3d_motion_association *association,const char *name)
{
    if (strcmp(name,"IGNORED") == 0) return UINT32_MAX;
    struct x3d_motion_joint key = {.name = (char *)name};
    if (association->joint_count == 0) return UINT32_MAX;
    const struct x3d_motion_joint *joint = bsearch(&key,association->joints,association->joint_count,
        sizeof(*association->joints),compare_motion_joints);
    if (joint == NULL && strcmp(name,"HumanoidRoot") == 0) {
        key.name = "humanoid_root";
        joint = bsearch(&key,association->joints,association->joint_count,sizeof(*association->joints),compare_motion_joints);
    }
    if (joint == NULL || (joint != association->joints && strcmp(joint[-1].name,key.name) == 0) ||
        (joint+1 != association->joints+association->joint_count && strcmp(joint[1].name,key.name) == 0)) return UINT32_MAX;
    return joint->route_node;
}

static sulfur_status prepare_motion_associations(struct conversion *conversion,const struct inline_instance *scope)
{
    sulfur_x3d *root = conversion->composition->root;
    const sulfur_x3d_document *document = scope->document;
    for (uint32_t i = 0; i < scope->model->binding_count; ++i) {
        const sulfur_x3d_node *humanoid = sulfur_x3d_get_node(document,i);
        const uint32_t definition = scope->model->bindings[i].published.definition;
        if (definition == UINT32_MAX || humanoid->use != NULL || strcmp(humanoid->type,"HAnimHumanoid") != 0) continue;
        const sulfur_x3d_field *mask = sulfur_x3d_find_field(document,i,"motionsEnabled");
        uint32_t slot = 0;
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document,humanoid->first_child); child != NULL;
            child = sulfur_x3d_get_node(document,child->next_sibling)) {
            if (strcmp(child->type,"HAnimMotion") != 0 || !hanim_container(child,"motions")) continue;
            const sulfur_x3d_node *motion = resolved_node(conversion,child,"motions",true);
            if (motion == NULL) continue;
            if (root->motion_count == X3D_MOTION_GROUPS) return SULFUR_STATUS_INVALID_RANGE;
            uint32_t motion_node, owner;
            sulfur_status status = prepare_route_field(conversion,scope,motion,ROUTE_MOTION,NULL,&motion_node);
            if (status == SULFUR_STATUS_SUCCESS) status = prepare_route_field(conversion,scope,humanoid,ROUTE_TRANSFORM,NULL,&owner);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            void *grown = grow(root->motions,root->motion_count,&root->motion_capacity,sizeof(*root->motions));
            if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            root->motions = grown;
            struct x3d_motion_association *entry = &root->motions[root->motion_count++];
            *entry = (struct x3d_motion_association){.motion_node = motion_node,.humanoid = owner,.slot = slot,
                .enabled = mask == NULL || slot >= mask->count || mask->value.booleans[slot]};
            ++slot;
            uint32_t count;
            const uint32_t *children = sulfur_scene_get_definition_children(scope->model->scene,definition,&count);
            for (uint32_t j = 0; j < count && status == SULFUR_STATUS_SUCCESS; ++j) {
                status = collect_motion_joints(conversion,scope,entry,children[j]);
            }
            if (status != SULFUR_STATUS_SUCCESS) return status;
            if (entry->joint_count > 1) qsort(entry->joints,entry->joint_count,sizeof(*entry->joints),compare_motion_joints);
            const struct x3d_motion *data = root->route_nodes[motion_node].motion;
            for (uint32_t j = 0; j < data->group_count; ++j) {
                const char *name = data->groups[j].name;
                if (strcmp(name,"IGNORED") != 0 && motion_joint(entry,name) == UINT32_MAX) {
                    if (!conversion->composition->config->recover_malformed_assets) {
                        return invalid_field(conversion,motion,"joints","HAnimMotion joint is missing or ambiguous in its humanoid");
                    }
                    conversion_warning(conversion,motion,"joints", "Ignored a motion channel with a missing or ambiguous joint name",
                SULFUR_X3D_DIAGNOSTIC_REFERENCE, false);
                }
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status prepare_routes(struct composition *composition, const struct inline_instance *scope)
{
    sulfur_x3d *root = composition->root;
    const sulfur_x3d_info *document = sulfur_x3d_get_info(scope->document);
    struct conversion conversion = {.composition = composition,.model = root,.document = scope->document,.angle_unit = 1};
    for (size_t i = 0; i < document->metadata_count; ++i) {
        const sulfur_x3d_metadata *metadata = sulfur_x3d_get_metadata(scope->document,i);
        if (metadata->kind == SULFUR_X3D_UNIT && strcmp(metadata->category,"angle") == 0) {
            conversion.angle_unit = metadata->conversion_factor;
        }
    }
    sulfur_status status = prepare_names(&conversion,scope);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const unsigned version = (unsigned)strtoul(document->version,NULL,10);
    size_t connections;
    const x3d_proto_connection *proto = x3d_document_proto_connections(scope->document,&connections);
    for (size_t i = 0; i < connections; ++i) {
        const x3d_proto_connection *edge = &proto[i];
        const sulfur_x3d_node *interface = sulfur_x3d_get_node(scope->document,edge->interface_node);
        const sulfur_x3d_node *body = sulfur_x3d_get_node(scope->document,edge->node);
        const enum x3d_route_node_kind kind = route_node_kind(body);
        const sulfur_x3d_field_definition *outer = resolve_route_field(scope->document,interface,edge->interface_field,
            version,!edge->input);
        const sulfur_x3d_field_definition *inner = resolve_route_field(scope->document,body,edge->node_field,
            version,!edge->input);
        if (outer == NULL || inner == NULL || !route_field_supported(kind,inner)) {
            unsupported(&conversion,body,edge->node_field,"Prototype initialization is supported but this connected field has no runtime behavior");
            continue;
        }
        if (root->proto_route_count >= X3D_ROUTE_LIMIT-root->route_count) return SULFUR_STATUS_INVALID_RANGE;
        struct x3d_proto_route *grown = grow_routes(root->proto_routes,root->proto_route_count,
            &root->proto_route_capacity,sizeof(*grown));
        if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        root->proto_routes = grown;
        struct x3d_proto_route *route = &grown[root->proto_route_count++];
        *route = (struct x3d_proto_route){.input = edge->input,.output = edge->output};
        status = prepare_route_field(&conversion,scope,interface,ROUTE_PROTOTYPE,outer,&route->interface);
        if (status == SULFUR_STATUS_SUCCESS) status = prepare_route_field(&conversion,scope,body,kind,inner,&route->body);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    static const char *const sensor_fields[] = {"enabled","description","autoOffset","axisRotation","minPosition",
        "maxPosition","offset","diskAngle","minAngle","maxAngle","deletionAllowed","center","size","isActive","isOver",
        "touchTime","hitPoint_changed","hitNormal_changed","hitTexCoord_changed","translation_changed",
        "trackPoint_changed","rotation_changed","actionKeyPress","actionKeyRelease","keyPress","keyRelease","shiftKey",
        "controlKey","altKey","enteredText","finalText","enterTime","exitTime","position_changed","orientation_changed",
        "centerOfRotation_changed","collideTime","targetObject"};
    for (uint32_t i = 0; i < document->node_count; ++i) {
        const sulfur_x3d_node *source = sulfur_x3d_get_node(scope->document,i);
        const bool displacer = strcmp(source->type,"HAnimDisplacer") == 0 && scene_statement(scope->document,source);
        const bool motion = strcmp(source->type,"HAnimMotion") == 0 && scene_statement(scope->document,source);
        const bool utility = event_utility(source->type) && scene_statement(scope->document,source);
        const bool script = composition->config->enable_scripts && strcmp(source->type,"Script") == 0 &&
            scene_statement(scope->document,source);
        const struct x3d_mesh *geometry = scope->model->bindings[i].geometry;
        const bool indexed = geometry != NULL && (geometry->script_geometry || geometry->animated_polygon) &&
            geometry->geometry_source == i;
        const bool extrusion = geometry != NULL && geometry->extrusion != NULL &&
            geometry->geometry_source == i && source->def != NULL;
        const bool image = source->def != NULL && scope->model->bindings[i].texture_resolved &&
            strcmp(source->type,"ImageTexture") == 0;
        const bool acoustic = scope->model->bindings[i].acoustic_authored;
        if (source->use != NULL || (scope->model->bindings[i].published.definition == UINT32_MAX &&
            !displacer && !motion && !utility && !script && !indexed && !extrusion && !image && !acoustic)) continue;
        const bool sensor = x3d_sensor_kind(source->type) != SENSOR_NONE;
        const bool group = grouping_node(source->type);
        const bool inline_node = strcmp(source->type,"Inline") == 0;
        const bool hanim = hanim_transform(source->type) || strcmp(source->type,"HAnimSegment") == 0;
        const bool audio = acoustic || audio_source_node(source->type) || audio_group_node(source->type);
        if (!sensor && !group && !inline_node && !hanim && !displacer && !motion && !utility && !script &&
            !indexed && !extrusion && !image && !audio) continue;
        if (root->node_count >= X3D_ROUTE_TARGET_LIMIT) return SULFUR_STATUS_INVALID_RANGE;
        uint32_t index;
        const enum x3d_route_node_kind kind = route_node_kind(source);
        sulfur_status status = prepare_route_field(&conversion,scope,source,kind,NULL,&index);
        const char *const group_fields[] = {"addChildren","removeChildren","children","axisOfRotation"};
        const char *const inline_fields[] = {"load","url","autoRefresh","autoRefreshTimeLimit"};
        const char *const hanim_fields[] = {"visible","translation","rotation","center","scale","scaleOrientation","motionsEnabled"};
        const char *const displacer_fields[] = {"weight","coordIndex","displacements"};
        const char *const utility_fields[] = {"set_boolean","inputTrue","inputFalse","inputNegate","triggerTime",
            "set_triggerTime","triggerTrue","integerKey","triggerValue","next","previous","set_fraction","key","keyValue","value_changed"};
        const char *const extrusion_fields[] = {"set_crossSection","set_spine","set_scale","set_orientation"};
        const char *const *fields[] = {sensor_fields,group_fields,inline_fields,hanim_fields,displacer_fields,utility_fields,
            extrusion_fields};
        const size_t counts[] = {sensor ? sizeof(sensor_fields)/sizeof(*sensor_fields) : 0,
            group ? sizeof(group_fields)/sizeof(*group_fields) : 0,
            inline_node ? sizeof(inline_fields)/sizeof(*inline_fields) : 0,
            hanim ? sizeof(hanim_fields)/sizeof(*hanim_fields) : 0, displacer ? sizeof(displacer_fields)/sizeof(*displacer_fields) : 0,
            utility ? sizeof(utility_fields)/sizeof(*utility_fields) : 0,
            extrusion ? sizeof(extrusion_fields)/sizeof(*extrusion_fields) : 0};
        const unsigned version = (unsigned)strtoul(document->version,NULL,10);
        for (size_t set = 0; set < sizeof(fields)/sizeof(*fields); ++set) {
            for (size_t j = 0; j < counts[set] && status == SULFUR_STATUS_SUCCESS; ++j) {
                const sulfur_x3d_field_definition *field = sulfur_x3d_find_field_definition(source->type,fields[set][j],version);
                if (field != NULL) status = prepare_route_field(&conversion,scope,source,kind,field,&index);
            }
        }
        if (image && status == SULFUR_STATUS_SUCCESS)
            status = prepare_route_field(&conversion,scope,source,kind,
                sulfur_x3d_find_field_definition("ImageTexture","url",version),&index);
        if ((motion || audio) && status == SULFUR_STATUS_SUCCESS) {
            size_t field_count;
            const sulfur_x3d_field_definition *definitions = sulfur_x3d_get_field_definitions(source->type,&field_count);
            for (size_t j = 0; j < field_count && status == SULFUR_STATUS_SUCCESS; ++j) {
                if (route_field_supported(kind,&definitions[j]) && (!audio || version >= definitions[j].minimum_major))
                    status = prepare_route_field(&conversion,scope,source,kind,&definitions[j],&index);
            }
        }
        if (script && status == SULFUR_STATUS_SUCCESS) {
            status = prepare_route_field(&conversion,scope,source,kind,
                sulfur_x3d_find_field_definition("Script","url",version),&index);
            const sulfur_x3d_field_definition *load = sulfur_x3d_find_field_definition("Script","load",version);
            if (load != NULL && status == SULFUR_STATUS_SUCCESS)
                status = prepare_route_field(&conversion,scope,source,kind,load,&index);
            if (status == SULFUR_STATUS_SUCCESS) status = prepare_script_references(&conversion,scope,source);
            size_t field_count;
            const sulfur_x3d_field_definition *definitions = sulfur_x3d_get_script_fields(scope->document,i,&field_count);
            for (size_t j = 0; j < field_count && status == SULFUR_STATUS_SUCCESS; ++j) {
                if (strcmp(definitions[j].name,"url") != 0 && route_field_supported(ROUTE_SCRIPT,&definitions[j]))
                    status = prepare_route_field(&conversion,scope,source,kind,&definitions[j],&index);
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    sulfur_status associated = prepare_motion_associations(&conversion,scope);
    if (associated != SULFUR_STATUS_SUCCESS) return associated;
    for (uint32_t i = 0; i < document->node_count; ++i) {
        const sulfur_x3d_node *source = sulfur_x3d_get_node(scope->document,i);
        if (strcmp(source->type,"ROUTE") != 0) continue;
        if (!scene_statement(scope->document,source)) continue;
        if (root->route_count >= X3D_ROUTE_LIMIT-root->proto_route_count) return SULFUR_STATUS_INVALID_RANGE;
        const sulfur_status alive = composition_status(composition);
        if (alive != SULFUR_STATUS_SUCCESS) return alive;
        void *grown = grow_routes(root->routes,root->route_count,&root->route_capacity,sizeof(*root->routes));
        if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        root->routes = grown;
        struct x3d_route *route = &root->routes[root->route_count++];
        *route = (struct x3d_route){.info = {.document = scope->model->document_index,.scope = scope->scope,
            .source_node = i,.status = SULFUR_X3D_ROUTE_INVALID},.from = UINT32_MAX,.to = UINT32_MAX,
            .from_import = UINT32_MAX,.to_import = UINT32_MAX};
        const char *const names[] = {"fromNode","fromField","toNode","toField"};
        const char **values[] = {&route->info.from_node,&route->info.from_field,&route->info.to_node,&route->info.to_field};
        const char *bad_field = NULL;
        for (unsigned k = 0; k < 4; ++k) {
            const sulfur_x3d_field *field = sulfur_x3d_find_field(scope->document,i,names[k]);
            *values[k] = strdup(field != NULL ? field->value.strings[0] : "");
            if (*values[k] == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            if (**values[k] == '\0' && bad_field == NULL) bad_field = names[k];
        }
        const char *reason = "ROUTE requires four non-empty endpoint attributes";
        bool deferred = false, unsupported_route = false;
        const uint32_t name_scope = x3d_document_name_scope(scope->document,i);
        const sulfur_x3d_node *from = x3d_document_find_def(scope->document,i,route->info.from_node);
        const sulfur_x3d_node *to = x3d_document_find_def(scope->document,i,route->info.to_node);
        if (from == NULL) route->from_import = find_name(root,scope->scope,name_scope,route->info.from_node,true);
        if (to == NULL) route->to_import = find_name(root,scope->scope,name_scope,route->info.to_node,true);
        if (bad_field == NULL && (route->from_import != UINT32_MAX || route->to_import != UINT32_MAX)) {
            const sulfur_x3d_node *nodes[] = {from,to};
            const char *fields[] = {route->info.from_field,route->info.to_field};
            const uint32_t imports[] = {route->from_import,route->to_import};
            uint32_t *indexes[] = {&route->from,&route->to};
            unsigned endpoint = 0;
            for (; endpoint < 2; ++endpoint) {
                if (imports[endpoint] != UINT32_MAX) {
                    if (root->names[imports[endpoint]].info.status != SULFUR_X3D_NAME_INVALID) continue;
                    reason = "ROUTE refers to an invalid IMPORT declaration";
                    break;
                }
                const sulfur_x3d_node *local = nodes[endpoint];
                if (local == NULL || !scene_statement(scope->document,local)) {
                    reason = "ROUTE DEF is missing from this document namespace";
                    break;
                }
                const enum x3d_route_node_kind kind = route_node_kind(local);
                const sulfur_x3d_field_definition *field = resolve_route_field(scope->document,local,fields[endpoint],version,endpoint == 0);
                if (field == NULL || !route_field_supported(kind,field)) {
                    reason = "Local ROUTE field is unavailable or has incompatible access";
                    break;
                }
                status = prepare_route_field(&conversion,scope,local,kind,field,indexes[endpoint]);
                if (status != SULFUR_STATUS_SUCCESS) return status;
            }
            if (endpoint == 2) {
                route->info.status = SULFUR_X3D_ROUTE_PENDING;
                conversion_diagnostic(&route->info.diagnostic,SULFUR_X3D_DIAGNOSTIC_NONE,source,NULL,"");
                diagnostic_source(&route->info.diagnostic,scope->document);
                continue;
            }
            bad_field = names[2*endpoint];
        }
        if (bad_field == NULL && (from == NULL || to == NULL || !scene_statement(scope->document,from) ||
            !scene_statement(scope->document,to))) {
            bad_field = from == NULL ? "fromNode" : "toNode";
            reason = "ROUTE DEF is missing from this document namespace";
        }
        if (bad_field == NULL) {
            const sulfur_x3d_field_definition *output = resolve_route_field(scope->document,from,route->info.from_field,version,true);
            const sulfur_x3d_field_definition *input = resolve_route_field(scope->document,to,route->info.to_field,version,false);
            const enum x3d_route_node_kind from_kind = route_node_kind(from), to_kind = route_node_kind(to);
            const bool defer_from = deferred_node(from) && !(composition->config->enable_scripts && from_kind == ROUTE_SCRIPT);
            const bool defer_to = deferred_node(to) && !(composition->config->enable_scripts && to_kind == ROUTE_SCRIPT);
            if (defer_from || defer_to) {
                route->info.status = SULFUR_X3D_ROUTE_UNSUPPORTED;
                bad_field = defer_from ? "fromField" : "toField";
                deferred = true;
                reason = "ROUTE depends on document-supplied execution";
            } else if ((!from->recognized && output == NULL) || (!to->recognized && input == NULL)) {
                route->info.status = SULFUR_X3D_ROUTE_UNSUPPORTED;
                bad_field = !from->recognized && output == NULL ? "fromField" : "toField";
                unsupported_route = true;
                reason = "ROUTE endpoint belongs to an unsupported node";
            } else if (output == NULL || input == NULL) {
                bad_field = output == NULL ? "fromField" : "toField";
                reason = "ROUTE field is unavailable or has incompatible access";
            } else if (output->type != input->type) {
                reason = "ROUTE requires identical X3D field types";
                route->info.type = output->type;
            } else if (!route_field_supported(from_kind,output) || !route_field_supported(to_kind,input)) {
                route->info.type = output->type;
                route->info.status = SULFUR_X3D_ROUTE_UNSUPPORTED;
                bad_field = !route_field_supported(from_kind,output) ? "fromField" : "toField";
                unsupported_route = true;
                reason = "ROUTE field has no runtime support";
            } else if ((from_kind == ROUTE_SENSOR && scope->model->bindings[from->id].published.definition == UINT32_MAX) ||
                (to_kind == ROUTE_SENSOR && scope->model->bindings[to->id].published.definition == UINT32_MAX) ||
                (from_kind == ROUTE_INTERPOLATOR && scope->model->bindings[from->id].interpolator == NULL) ||
                (to_kind == ROUTE_INTERPOLATOR && scope->model->bindings[to->id].interpolator == NULL)) {
                route->info.type = output->type;
                route->info.status = SULFUR_X3D_ROUTE_UNSUPPORTED;
                reason = "ROUTE endpoint is unavailable in the converted scene";
            } else {
                sulfur_status status = prepare_route_field(&conversion,scope,from,from_kind,output,&route->from);
                if (status == SULFUR_STATUS_SUCCESS) status = prepare_route_field(&conversion,scope,to,to_kind,input,&route->to);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                route->info.type = output->type;
                route->info.status = SULFUR_X3D_ROUTE_ACTIVE;
                for (uint32_t r = 0; r+1 < root->route_count; ++r) {
                    if (root->routes[r].from == route->from && root->routes[r].to == route->to) {
                        route->info.status = SULFUR_X3D_ROUTE_DUPLICATE;
                        break;
                    }
                }
                conversion_diagnostic(&route->info.diagnostic,SULFUR_X3D_DIAGNOSTIC_NONE,source,NULL,"");
                diagnostic_source(&route->info.diagnostic,scope->document);
                continue;
            }
        }
        char description[192];
        snprintf(description,sizeof(description),"%s (%.28s.%.24s → %.28s.%.24s)",reason,
            route->info.from_node,route->info.from_field,route->info.to_node,route->info.to_field);
        conversion_diagnostic(&route->info.diagnostic, deferred ? SULFUR_X3D_DIAGNOSTIC_DEFERRED_EXECUTION :
            unsupported_route ? SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_RUNTIME : SULFUR_X3D_DIAGNOSTIC_ROUTE,
            source,bad_field,description);
        diagnostic_source(&route->info.diagnostic,scope->document);
        conversion_warning(&conversion,source,bad_field,description,route->info.diagnostic.kind, false);
    }
    return SULFUR_STATUS_SUCCESS;
}

static void release_inline_subscene(void *owner);

static sulfur_status publish_hierarchy(struct composition *composition, sulfur_scene *scene,
    struct inline_instance *instance, uint32_t parent)
{
    const sulfur_x3d *model = instance->model;
    const uint32_t count = inline_definition_slots(model->asset);
    if (model->external_model != NULL) {
        sulfur_x3d *root = composition->root;
        const uint32_t previous = root->definition_ref_count;
        const uint32_t refs = previous + count + 1;
        struct x3d_definition_ref *references = realloc(root->definition_refs, (size_t)refs * sizeof(*references));
        if (references == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        root->definition_refs = references;
        root->definition_ref_count = refs;
        for (uint32_t i = previous; i < refs; ++i) {
            references[i] = (struct x3d_definition_ref){.node = {UINT32_MAX, UINT32_MAX}};
        }
        if (instance->depth > root->inline_depth) {
            root->inline_depth = instance->depth;
        }
        const double scale = model->asset->unit_meters / instance->parent->model->asset->unit_meters;
        if (model->asset->native_scene != NULL) {
            return sulfur_scene_add_subscene(scene, parent, model->asset, scale, model->document_index, NULL, NULL);
        }
        sulfur_x3d *owner = instance->model;
        atomic_fetch_add_explicit(&owner->references, 1, memory_order_relaxed);
        const sulfur_status status = sulfur_scene_add_subscene(scene, parent, model->asset, scale, model->document_index,
            release_inline_subscene, owner);
        if (status != SULFUR_STATUS_SUCCESS) {
            sulfur_x3d_destroy(owner);
        }
        return status;
    }
    if (count != 0) {
        instance->definitions = calloc(count, sizeof(*instance->definitions));
        if (instance->definitions == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    sulfur_status status;
    for (uint32_t i = 0; i < count; ++i) {
        status = composition_status(composition);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        sulfur_scene_node definition = *sulfur_scene_get_definition(model->scene, i);
        if (definition.mesh != UINT32_MAX) {
            definition.mesh += model->mesh_offset;
        }
        if (definition.camera != UINT32_MAX) {
            definition.camera += model->camera_offset;
        }
        if (definition.light != UINT32_MAX) {
            definition.light += model->light_offset;
        }
        if (definition.has_navigation) {
            composition->root->default_headlight |= definition.navigation.headlight;
        }
        if (model->document_index != 0) {
            definition.id |= (uint64_t)model->document_index << 32;
        }
        status = sulfur_scene_add_definition(scene, &definition, &instance->definitions[i]);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t children;
        const uint32_t *ids = sulfur_scene_get_definition_children(model->scene, i, &children);
        for (uint32_t j = 0; j < children; ++j) {
            uint32_t edge;
            status = sulfur_scene_add_definition_child(scene, instance->definitions[i], instance->definitions[ids[j]], &edge);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    sulfur_x3d *root_model = composition->root;
    const uint32_t dependency_depth = instance->depth+model->external_depth;
    if (dependency_depth > root_model->inline_depth) root_model->inline_depth = dependency_depth;
    uint32_t *scope_inlines = grow_routes(root_model->scope_inlines,root_model->route_scope_count,
        &root_model->scope_capacity,sizeof(*scope_inlines));
    if (scope_inlines == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    root_model->scope_inlines = scope_inlines;
    instance->scope = root_model->route_scope_count++;
    scope_inlines[instance->scope] = parent;
    const uint32_t refs = root_model->definition_ref_count + count;
    if (count != 0) {
        struct x3d_definition_ref *grown = realloc(root_model->definition_refs,(size_t)refs*sizeof(*grown));
        if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        for (uint32_t i = root_model->definition_ref_count; i < refs; ++i) {
            grown[i] = (struct x3d_definition_ref){.node = {instance->scope,UINT32_MAX}};
        }
        root_model->definition_refs = grown;
        root_model->definition_ref_count = refs;
        for (uint32_t i = 0; i < model->binding_count; ++i) {
            const uint32_t def = model->bindings[i].published.definition;
            if (def != UINT32_MAX && grown[instance->definitions[def]].node.source_node == UINT32_MAX) {
                const sulfur_x3d_node *source = sulfur_x3d_get_node(instance->document,i);
                struct x3d_definition_ref *ref = &grown[instance->definitions[def]];
                ref->node.source_node = i;
                ref->transform_target = grouping_node(source->type) || token_in("Shape HAnimHumanoid",source->type);
                ref->hanim_segment = strcmp(source->type,"HAnimSegment") == 0;
            }
        }
    }
    instance->first_route_node = composition->root->node_count;
    status = prepare_routes(composition,instance);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const bool prior_inline_geometry = model->inline_geometry_bound;
    instance->model->inline_geometry_bound = true;
    for (uint32_t i = instance->first_route_node; instance->scope != 0 && i < composition->root->node_count; ++i) {
        const struct x3d_route_node *route = &composition->root->route_nodes[i];
        if (route->kind == ROUTE_EXTRUSION && !prior_inline_geometry) continue;
        for (uint32_t j = 0; route->target_meshes != NULL && j < route->target_count; ++j) {
            const struct x3d_mesh *mesh = route->target_meshes[j];
            if (mesh == NULL || (mesh->explicit_mesh == NULL && !mesh->script_geometry && !mesh->routed_text &&
                mesh->extrusion == NULL)) continue;
            if (instance->mesh_copies == NULL) {
                instance->mesh_copies = calloc(model->asset->mesh_count,sizeof(*instance->mesh_copies));
                if (instance->mesh_copies == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            uint32_t *copy = &instance->mesh_copies[mesh->index];
            if (*copy == 0) {
                sulfur_scene_mesh duplicate = model->asset->meshes[mesh->index];
                duplicate.geometry.images = composition->images;
                duplicate.geometry.image_count = composition->image_count;
                status = sulfur_scene_add_mesh(scene,&duplicate,copy);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                ++*copy;
            }
            sulfur_scene_node updated = *sulfur_scene_get_definition(scene,route->targets[j]);
            updated.mesh = *copy-1;
            status = sulfur_scene_set_definition(scene,route->targets[j],&updated);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    if (instance->mesh_copies != NULL) {
        for (uint32_t i = instance->first_route_node; i < composition->root->node_count; ++i) {
            struct x3d_route_node *route = &composition->root->route_nodes[i];
            if ((route->kind == ROUTE_INDEX || route->kind == ROUTE_TEXT || route->kind == ROUTE_EXTRUSION) &&
                route->generated_mesh != NULL &&
                route->generated_mesh->index != UINT32_MAX) {
                const uint32_t copy = instance->mesh_copies[route->generated_mesh->index];
                if (copy != 0) route->generated_mesh_index = copy-1;
            }
        }
    }
    if (instance->children != NULL) {
        for (uint32_t i = 0; i < model->binding_count; ++i) {
            struct inline_instance *child = instance->children[i];
            if (child == NULL) {
                continue;
            }
            const uint32_t id = instance->definitions[model->bindings[i].published.definition];
            const double ratio = child->model->asset->unit_meters / model->asset->unit_meters;
            if (!(ratio >= FLT_MIN && ratio <= FLT_MAX)) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            if (ratio != 1.0 && child->model->external_model == NULL) {
                sulfur_scene_node definition = *sulfur_scene_get_definition(scene, id);
                const float scale = (float)ratio;
                definition.rest.scale = (sulfur_vec3f){scale, scale, scale};
                definition.local.m[0] = scale;
                definition.local.m[5] = scale;
                definition.local.m[10] = scale;
                status = sulfur_scene_set_definition(scene, id, &definition);
                if (status != SULFUR_STATUS_SUCCESS) {
                    return status;
                }
            }
            status = publish_hierarchy(composition, scene, child, id);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    if (parent != UINT32_MAX) {
        for (uint32_t i = 0; i < model->binding_count; ++i) {
            const uint32_t root = model->bindings[i].root_definition;
            if (root != UINT32_MAX) {
                uint32_t edge;
                status = sulfur_scene_add_definition_child(scene, parent, instance->definitions[root], &edge);
                if (status != SULFUR_STATUS_SUCCESS) {
                    return status;
                }
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static void publish_bindings(const struct inline_instance *instance)
{
    sulfur_x3d *model = instance->model;
    if (!model->bindings_published) {
        for (uint32_t i = 0; i < model->binding_count; ++i) {
            sulfur_x3d_binding *binding = &model->bindings[i].published;
            if (binding->definition != UINT32_MAX) {
                binding->definition = instance->definitions[binding->definition];
            }
            if (binding->mesh != UINT32_MAX) {
                binding->mesh += model->mesh_offset;
            }
            if (binding->material != UINT32_MAX) {
                binding->material += model->material_offset;
            }
            if (binding->back_material != UINT32_MAX) {
                binding->back_material += model->material_offset;
            }
            if (binding->light != UINT32_MAX) {
                binding->light += model->light_offset;
            }
        }
        model->bindings_published = true;
    }
    if (instance->children != NULL) {
        for (uint32_t i = 0; i < model->binding_count; ++i) {
            if (instance->children[i] != NULL) {
                publish_bindings(instance->children[i]);
            }
        }
    }
}

static sulfur_status collect_viewpoints(struct composition *composition, sulfur_scene *scene,
    uint32_t definition, bool visible, bool parent_camera, bool *seen, uint32_t *occurrence, uint32_t *capacity)
{
    sulfur_x3d *model = composition->root;
    const sulfur_scene_node *node = sulfur_scene_get_definition(scene, definition);
    const uint32_t current = (*occurrence)++;
    if ((current & 1023U) == 0) {
        const sulfur_status status = composition_status(composition);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    visible = visible && node->visible && !node->collision_proxy;
    if ((node->id >> 32) == 0 && visible) {
        if (node->background != NULL && model->initial_background == UINT32_MAX) {
            model->initial_background = current;
            const sulfur_environment_backdrop *backdrop = node->background->source->backdrop;
            if (backdrop->sky_count != 0) model->info.background = backdrop->sky[0].color;
        }
        if (node->has_fog && !node->local_fog && model->initial_fog == UINT32_MAX) model->initial_fog = current;
    }
    if (node->has_navigation && !parent_camera && (node->id >> 32) == 0 && model->initial_navigation == UINT32_MAX) {
        model->initial_navigation = current;
    }
    const bool root_view = node->id == UINT64_MAX || (node->id >> 32) == 0;
    if ((visible || root_view) && (root_view || !seen[definition]) && node->camera != UINT32_MAX) {
        seen[definition] = true;
        const uint32_t count = model->info.viewpoint_count;
        uint32_t *viewpoints = grow(model->viewpoint_occurrences, count, capacity, sizeof(*viewpoints));
        if (viewpoints == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        model->viewpoint_occurrences = viewpoints;
        viewpoints[count] = current;
        ++model->info.viewpoint_count;
        if (node->id != UINT64_MAX) {
            ++model->info.authored_viewpoint_count;
        }
        if (root_view && model->info.initial_viewpoint == UINT32_MAX) {
            model->info.initial_viewpoint = count;
        }
    }
    uint32_t count;
    const uint32_t *children = sulfur_scene_get_definition_children(scene, definition, &count);
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_status status = collect_viewpoints(composition,scene,children[i],visible,node->camera != UINT32_MAX,seen,occurrence,capacity);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status instantiate_document(struct composition *composition, sulfur_scene *scene,
    const struct inline_instance *root)
{
    sulfur_x3d *model = root->model;
    model->info.initial_viewpoint = UINT32_MAX;
    uint32_t capacity = 0;
    bool *seen = calloc(composition->definitions, sizeof(*seen));
    if (seen == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < model->binding_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const uint32_t definition = model->bindings[i].root_definition;
        if (definition == UINT32_MAX) {
            continue;
        }
        uint32_t occurrence;
        status = sulfur_scene_instantiate(scene, root->definitions[definition], UINT32_MAX, &occurrence);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = collect_viewpoints(composition, scene, root->definitions[definition],true,false,seen, &occurrence, &capacity);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && model->default_view != UINT32_MAX) {
        uint32_t occurrence;
        status = sulfur_scene_instantiate(scene, root->definitions[model->default_view], UINT32_MAX, &occurrence);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = collect_viewpoints(composition, scene, root->definitions[model->default_view],true,false,seen, &occurrence, &capacity);
        }
    }
    free(seen);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (model->info.initial_viewpoint == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    status = sulfur_scene_set_initial_binding(scene,SULFUR_SCENE_BIND_VIEWPOINT,
        model->viewpoint_occurrences[model->info.initial_viewpoint]);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_set_initial_binding(scene,SULFUR_SCENE_BIND_BACKGROUND,model->initial_background);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_set_initial_binding(scene,SULFUR_SCENE_BIND_FOG,model->initial_fog);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_set_initial_binding(scene,SULFUR_SCENE_BIND_NAVIGATION,model->initial_navigation);
    }
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (model->default_headlight && !composition->config->suppress_headlight) {
        sulfur_scene_light light = sulfur_scene_light_default(SULFUR_LIGHT_DIRECTIONAL);
        light.name = "X3D headlight";
        light.direction = (sulfur_vec3f){0, 0, -1};
        light.profile.color_encoding = SULFUR_COLOR_LINEAR;
        light.profile.ambient_mode = SULFUR_LIGHT_AMBIENT_INDEPENDENT;
        light.profile.ambient = 0;
        sulfur_scene_node occurrence = sulfur_scene_node_default();
        occurrence.id = UINT64_MAX - 1;
        occurrence.name = light.name;
        occurrence.parent = model->viewpoint_occurrences[model->info.initial_viewpoint];
        light.ignore_ancestor_light_boundaries = true;
        status = sulfur_scene_add_light(scene, &light, &occurrence.light);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_add_node(scene, &occurrence, &model->headlight);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status convert_document(const sulfur_x3d_document *document,uint32_t inherited_depth,
    sulfur_x3d_document_diagnostic *diagnostic,sulfur_x3d **out)
{
    if (diagnostic != NULL) {
        *diagnostic = (sulfur_x3d_document_diagnostic){0};
    }
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    const sulfur_x3d_config *config = sulfur_x3d_get_config(document);
    if (config == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_x3d_composition_limits *limits = &config->composition;
    const sulfur_x3d_info *info = sulfur_x3d_get_info(document);
    const uint32_t nodes = info->node_count;
    struct composition composition = {.config = config, .nodes = nodes, .documents = 1,
        .parsed_bytes = info->retained_bytes,.inherited_depth = inherited_depth,
        .transfer.limit = {limits->max_requests,limits->max_transfer_bytes}};
    composition.deadline = asset_deadline_start(composition.config->composition.max_duration_ms,
        composition.config->cancelled, composition.config->cancel_user);
    if (nodes > limits->max_nodes) {
        conversion_diagnostic(diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, NULL, NULL, "Composed node limit exceeded");
        diagnostic_source(diagnostic, document);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    composition.images = calloc(X3D_IMAGE_COUNT, sizeof(*composition.images));
    if (composition.images == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_x3d *model = NULL;
    sulfur_status status = prepare_document(document,&composition,true,0,diagnostic,&model);
    struct inline_instance root = {.document = model != NULL && model->expanded_document != NULL ? model->expanded_document : document,
        .model = model};
    sulfur_scene *scene = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        composition.root = composition.last = model;
        model->canonical_source = model->source != NULL;
        composition.geometry_bytes = model->geometry_bytes;
        composition.interpolator_bytes = model->interpolator_bytes;
        composition.interpolator_count = model->interpolator_count;
        composition.definitions = sulfur_scene_definition_slots(model->asset) + model->default_headlight;
        model->info.document_count = 1;
        status = composition.definitions > limits->max_definitions ? SULFUR_STATUS_INVALID_RANGE :
            discover_inline(&composition, &root);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_create(NULL, &scene);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_scene_limits native_limits = {.max_depth = X3D_SCENE_DEPTH, .max_occurrences = limits->max_occurrences};
        status = sulfur_scene_set_limits(scene, &native_limits);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_set_axes(scene, model->asset->axes, model->asset->unit_meters);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = publish_interpolators(&composition);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = publish_documents(&composition, scene);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = publish_hierarchy(&composition, scene, &root, UINT32_MAX);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = instantiate_document(&composition, scene, &root);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        publish_bindings(&root);
    }
    release_inline_instance(&root);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = composition_status(&composition);
    }
    if (model != NULL && model->diagnostic_allocation_failed) status = SULFUR_STATUS_ALLOCATION_FAILED;
    if (status == SULFUR_STATUS_SUCCESS) {
        for (sulfur_x3d *source = model; source != NULL; source = source->next_document) {
            sulfur_scene_destroy(source->scene);
            source->scene = NULL;
            source->asset = NULL;
        }
        model->scene = scene;
        model->asset = sulfur_scene_get_asset(scene);
        model->images = composition.images;
        model->image_count = composition.image_count;
        model->composition_limits = *limits;
        model->requests = (uint32_t)composition.transfer.used.requests;
        model->transferred = composition.transfer.used.bytes;
        model->composed_nodes = composition.nodes;
        const size_t retained[] = {composition.geometry_bytes,composition.image_bytes,composition.parsed_bytes};
        const size_t retained_limit[] = {limits->max_geometry_bytes,limits->max_image_bytes,config->limits.max_retained_bytes};
        memcpy(model->retained_bytes,retained,sizeof(retained));
        memcpy(model->inline_retained_limit,retained_limit,sizeof(retained_limit));
        model->font_cache = composition.font_cache;
        model->imported_document = x3d_document_retain(document);
        *out = model;
    } else {
        sulfur_scene_destroy(scene);
        sulfur_x3d_destroy(model);
        discard_images(&composition, 0, 0);
        free(composition.images);
        sulfur_font_cache_destroy(composition.font_cache);
        if (diagnostic != NULL && diagnostic->kind == SULFUR_X3D_DIAGNOSTIC_NONE) {
            conversion_diagnostic(diagnostic, status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
                SULFUR_X3D_DIAGNOSTIC_CONVERSION, NULL, NULL, "Could not compose the X3D scene");
        }
        diagnostic_source(diagnostic, document);
    }
    return status;
}

sulfur_status sulfur_x3d_document_convert(const sulfur_x3d_document *document,
    sulfur_x3d_document_diagnostic *diagnostic,sulfur_x3d **out)
{
    const sulfur_x3d_config *config = sulfur_x3d_get_config(document);
    const sulfur_x3d_info *info = sulfur_x3d_get_info(document);
    const char *source = info != NULL ? info->source : NULL;
    const asset_deadline deadline = asset_deadline_start(config != NULL ? config->composition.max_duration_ms : 0,
        config != NULL ? config->cancelled : NULL, config != NULL ? config->cancel_user : NULL);
    char *root = source != NULL && *source == '/' && config->resolve_relative == asset_resolve_location ?
        asset_parent_directory(source) : NULL;
    asset_load_scope scope = {.root = root, .deadline = &deadline};
    const bool owner = asset_scope_begin(&scope);
    const sulfur_status status = convert_document(document, 0, diagnostic, out);
    asset_scope_end(&scope, owner);
    free(root);
    return status;
}

static const sulfur_x3d *document_model(const sulfur_x3d *model, uint32_t document_index)
{
    while (model != NULL && model->document_index < document_index) {
        model = model->next_document;
    }
    return model != NULL && model->document_index == document_index ? model : NULL;
}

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

static void release_x3d_interpolation(void *data)
{
    struct x3d_interpolation_workspace *workspace = data;
    for (uint32_t i = 0; i < workspace->count; ++i) {
        struct x3d_interpolator_state *state = &workspace->states[i];
        free(state->authored_edits[0]);
        free(state->authored_edits[1]);
        sulfur_animation_interpolator_destroy(state->keys);
        x3d_nurbs_destroy(&state->nurbs);
        free(state->buffer);
    }
    free(workspace);
}

uint32_t sulfur_x3d_interpolator_count(const sulfur_x3d *model)
{
    return model != NULL ? model->interpolator_count : 0;
}

const sulfur_x3d_interpolator_info *sulfur_x3d_get_interpolator(const sulfur_x3d *model, uint32_t index)
{
    return index < sulfur_x3d_interpolator_count(model) ? &model->interpolators[index]->info : NULL;
}

sulfur_status sulfur_x3d_find_interpolator(const sulfur_x3d *model, uint32_t document, uint32_t source_node,
    uint32_t *index)
{
    if (model == NULL || index == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_x3d *source = document_model(model, document);
    if (source == NULL || source_node >= source->binding_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const uint32_t canonical = source->bindings[source_node].published.source_node;
    const struct x3d_interpolator *interpolator = canonical < source->binding_count ?
        source->bindings[canonical].interpolator : NULL;
    if (interpolator == NULL) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *index = interpolator->index;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status x3d_interpolation_workspace(const sulfur_x3d *model, sulfur_scene_instance *instance,
    uint32_t index, struct x3d_interpolation_workspace **out)
{
    if (model == NULL || instance == NULL || sulfur_scene_instance_get_source_asset(instance) != model->asset) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (index >= model->interpolator_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    struct x3d_interpolation_workspace *workspace = sulfur_scene_get_interpolation_workspace(instance);
    if (workspace == NULL) {
        workspace = calloc(1, sizeof(*workspace) + model->interpolator_count*sizeof(*workspace->states));
        if (workspace == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        workspace->count = model->interpolator_count;
        sulfur_scene_set_interpolation_workspace(instance, workspace, release_x3d_interpolation);
    }
    *out = workspace;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status x3d_rotation_result(sulfur_quatd rotation, double unit, float output[4])
{
    sulfur_vec3d axis;
    double radians;
    const sulfur_status status = sulfur_quatd_to_axis_angle(rotation, &axis, &radians);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    radians /= unit;
    if (!isfinite(radians) || fabs(radians) > FLT_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    memcpy(output,(float[]){(float)axis.x,(float)axis.y,(float)axis.z,(float)radians},4*sizeof(float));
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status x3d_sample_nurbs(const struct x3d_interpolator *interpolator, const struct x3d_nurbs *nurbs,
    sulfur_vec2d lower, sulfur_vec2d upper, sulfur_vec2f fraction, float output[4],
    sulfur_x3d_interpolator_result *result)
{
    const sulfur_vec2d parameter = {fmax(lower.x,fmin(upper.x,fraction.x)),fmax(lower.y,fmin(upper.y,fraction.y))};
    sulfur_vec3d position;
    if (interpolator->type->surface) {
        sulfur_nurbs_surface_result evaluated;
        const sulfur_status status = sulfur_nurbs_surface_evaluate_f64(&nurbs->surface, parameter, &evaluated);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        position = evaluated.position;
        result->has_normal = evaluated.normal_defined;
        result->normal = (sulfur_vec3f){(float)evaluated.normal.x,(float)evaluated.normal.y,(float)evaluated.normal.z};
    } else {
        const sulfur_nurbs_curve curve = x3d_nurbs_curve(nurbs);
        sulfur_nurbs_curve_result evaluated;
        const sulfur_status status = sulfur_nurbs_curve_evaluate_f64(&curve, parameter.x, &evaluated);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (result->type == SULFUR_X3D_SFROTATION) {
            sulfur_quatd rotation;
            const sulfur_status oriented = sulfur_animation_direction_rotation((sulfur_vec3d){0,0,1}, evaluated.derivative, &rotation);
            return oriented == SULFUR_STATUS_SUCCESS ? x3d_rotation_result(rotation, interpolator->angle_unit, output) : oriented;
        }
        position = evaluated.position;
    }
    if (fabs(position.x) > FLT_MAX || fabs(position.y) > FLT_MAX || fabs(position.z) > FLT_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    memcpy(output,(float[]){(float)position.x,(float)position.y,(float)position.z},3*sizeof(float));
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status x3d_evaluate_interpolator(const struct x3d_interpolator *interpolator,
    struct x3d_interpolation_workspace *workspace, sulfur_vec2f fraction, double timestamp, bool initial)
{
    struct x3d_interpolator_state *state = &workspace->states[interpolator->index];
    const struct x3d_interpolator_type *type = interpolator->type;
    const sulfur_animation_interpolator *keys = state->replaced ? state->keys : interpolator->keys;
    const struct x3d_nurbs *nurbs = state->replaced ? &state->nurbs : &interpolator->nurbs;
    const sulfur_vec2d lower = state->replaced ? state->lower : interpolator->info.lower;
    const sulfur_vec2d upper = state->replaced ? state->upper : interpolator->info.upper;
    const size_t size = type->nurbs ? (nurbs->points != NULL ? type->components : 0) :
        sulfur_animation_interpolator_output_size(keys);
    const unsigned components = type->mode == SULFUR_ANIMATION_INTERPOLATE_EASE ? 1 : type->components;
    sulfur_x3d_interpolator_result result = {.type = type->output, .components = components,
        .key_count = state->replaced ? state->key_count : interpolator->info.key_count,
        .fraction = fraction, .timestamp = timestamp, .has_event = !initial && size != 0};
    const size_t output_size = size != 0 ? size : (type->array ? 0 : components);
    float *buffer = state->buffer;
    if (output_size > state->capacity) {
        if (workspace->buffer_bytes + output_size*sizeof(float) > X3D_INTERPOLATOR_BYTES) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        buffer = malloc(output_size*sizeof(float));
        if (buffer == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (size == 0 || (initial && (type->nurbs || type->mode == SULFUR_ANIMATION_INTERPOLATE_EASE))) {
        if (output_size != 0) {
            memset(buffer, 0, output_size*sizeof(float));
            if (type->output == SULFUR_X3D_SFROTATION) {
                buffer[2] = 1;
            }
        }
    } else if (type->nurbs) {
        float output[4];
        status = x3d_sample_nurbs(interpolator, nurbs, lower, upper, fraction, output, &result);
        if (status == SULFUR_STATUS_SUCCESS) {
            memcpy(buffer, output, size*sizeof(float));
        }
    } else {
        const bool rotation = type->output == SULFUR_X3D_SFROTATION;
        float q[4];
        status = sulfur_animation_interpolator_sample(keys, initial ? nextafter(lower.x, -INFINITY) : fraction.x,
            rotation ? q : buffer, output_size);
        if (status == SULFUR_STATUS_SUCCESS && rotation) {
            status = x3d_rotation_result((sulfur_quatd){q[0],q[1],q[2],q[3]}, interpolator->angle_unit, buffer);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        if (buffer != state->buffer) {
            free(buffer);
        }
        return status;
    }
    if (buffer != state->buffer) {
        free(state->buffer);
        workspace->buffer_bytes += (output_size-state->capacity)*sizeof(float);
        state->buffer = buffer;
        state->capacity = output_size;
    }
    result.values = output_size != 0 ? buffer : NULL;
    result.count = (uint32_t)(output_size/components);
    state->result = result;
    state->initialized = true;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_x3d_interpolator_sample(const sulfur_x3d *model, sulfur_scene_instance *instance,
    uint32_t index, sulfur_vec2f fraction, double timestamp)
{
    if (!isfinite(fraction.x) || !isfinite(timestamp)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_x3d_interpolator_info *info = sulfur_x3d_get_interpolator(model, index);
    if (info != NULL && info->input_type == SULFUR_X3D_SFFLOAT) {
        fraction.y = 0;
    } else if (!isfinite(fraction.y)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct x3d_interpolation_workspace *workspace;
    const sulfur_status status = x3d_interpolation_workspace(model, instance, index, &workspace);
    return status == SULFUR_STATUS_SUCCESS ?
        x3d_evaluate_interpolator(model->interpolators[index], workspace, fraction, timestamp, false) : status;
}

sulfur_status sulfur_x3d_interpolator_get_result(const sulfur_x3d *model, sulfur_scene_instance *instance,
    uint32_t index, sulfur_x3d_interpolator_result *result)
{
    if (result == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct x3d_interpolation_workspace *workspace;
    sulfur_status status = x3d_interpolation_workspace(model, instance, index, &workspace);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const struct x3d_interpolator_state *state = &workspace->states[index];
    if (!state->initialized) {
        status = x3d_evaluate_interpolator(model->interpolators[index], workspace, (sulfur_vec2f){0,0}, 0, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *result = state->result;
    }
    return status;
}

static void commit_interpolator_replacement(struct x3d_interpolation_workspace *workspace,
    struct x3d_interpolator_state *state, size_t bytes, sulfur_vec2d lower, sulfur_vec2d upper, uint32_t key_count)
{
    workspace->override_bytes = workspace->override_bytes - state->override_bytes + bytes;
    state->override_bytes = bytes;
    state->lower = lower;
    state->upper = upper;
    state->key_count = key_count;
    state->replaced = true;
    state->initialized = false;
}

sulfur_status sulfur_x3d_interpolator_replace(const sulfur_x3d *model, sulfur_scene_instance *instance,
    uint32_t index, const sulfur_x3d_interpolator_values *values)
{
    if (values == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct x3d_interpolation_workspace *workspace;
    sulfur_status status = x3d_interpolation_workspace(model, instance, index, &workspace);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const struct x3d_interpolator *interpolator = model->interpolators[index];
    const struct x3d_interpolator_type *type = interpolator->type;
    if (type->nurbs || (values->closed && type->mode != SULFUR_ANIMATION_INTERPOLATE_SPLINE) ||
        (values->normalize_velocity && type->mode != SULFUR_ANIMATION_INTERPOLATE_SPLINE &&
            type->mode != SULFUR_ANIMATION_INTERPOLATE_SQUAD)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct x3d_interpolator_state *state = &workspace->states[index];
    const uint64_t bytes = x3d_key_bytes(type, values);
    if (bytes > X3D_INTERPOLATOR_BYTES - workspace->override_bytes + state->override_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_animation_interpolator *sampler;
    status = x3d_interpolator_keys(interpolator, values, &sampler);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_animation_interpolator_destroy(state->keys);
        state->keys = sampler;
        commit_interpolator_replacement(workspace, state, bytes,
            (sulfur_vec2d){values->key_count != 0 ? values->keys[0] : 0,0},
            (sulfur_vec2d){values->key_count != 0 ? values->keys[values->key_count-1] : 1,1}, values->key_count);
    }
    return status;
}

sulfur_status sulfur_x3d_interpolator_replace_nurbs(const sulfur_x3d *model, sulfur_scene_instance *instance,
    uint32_t index, const sulfur_nurbs_surface *description)
{
    if (description == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct x3d_interpolation_workspace *workspace;
    sulfur_status status = x3d_interpolation_workspace(model, instance, index, &workspace);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const struct x3d_interpolator_type *type = model->interpolators[index]->type;
    if (!type->nurbs || (!type->surface && description->v.count != 0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct x3d_interpolator_state *state = &workspace->states[index];
    const uint64_t count = (uint64_t)description->u.count*(type->surface ? description->v.count : 1);
    if (count > X3D_NURBS_CONTROLS) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    struct x3d_nurbs nurbs = {0};
    if (count == 0) {
        if (description->u.count != 0 || description->v.count != 0 || description->weight_count != 0) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        x3d_nurbs_destroy(&state->nurbs);
        state->nurbs = nurbs;
        commit_interpolator_replacement(workspace, state, 0, (sulfur_vec2d){0,0}, (sulfur_vec2d){1,1}, 0);
        return SULFUR_STATUS_SUCCESS;
    }
    if (description->control_points == NULL || (description->weight_count != 0 &&
        (description->weights == NULL || description->weight_count != count))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_nurbs_axis *axes[] = {&description->u, &description->v};
    const unsigned axis_count = type->surface ? 2 : 1;
    sulfur_vec2d domains[2] = {{0,1},{0,1}};
    size_t bytes = count*sizeof(sulfur_vec3d) + description->weight_count*sizeof(double);
    for (unsigned i = 0; i < axis_count; ++i) {
        if (sulfur_nurbs_continuous_axis_domain(axes[i],&domains[i]) != SULFUR_STATUS_SUCCESS) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        bytes += axes[i]->knot_count*sizeof(double);
    }
    if (bytes > X3D_INTERPOLATOR_BYTES - workspace->override_bytes + state->override_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_vec3d p = description->control_points[i];
        if (!isfinite(p.x) || !isfinite(p.y) || !isfinite(p.z) ||
            (description->weight_count != 0 && !(description->weights[i] > 0 && isfinite(description->weights[i])))) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    nurbs.surface = *description;
    nurbs.points = malloc(count*sizeof(*nurbs.points));
    if (description->weight_count != 0) {
        nurbs.weights = malloc(count*sizeof(*nurbs.weights));
    }
    if (nurbs.points == NULL || (description->weight_count != 0 && nurbs.weights == NULL)) {
        x3d_nurbs_destroy(&nurbs);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(nurbs.points, description->control_points, count*sizeof(*nurbs.points));
    if (nurbs.weights != NULL) {
        memcpy(nurbs.weights, description->weights, count*sizeof(*nurbs.weights));
    }
    nurbs.surface.control_points = nurbs.points;
    nurbs.surface.weights = nurbs.weights;
    sulfur_nurbs_axis *destination[] = {&nurbs.surface.u, &nurbs.surface.v};
    for (unsigned i = 0; i < axis_count; ++i) {
        const size_t size = axes[i]->knot_count*sizeof(double);
        nurbs.knots[i] = malloc(size);
        if (nurbs.knots[i] == NULL) {
            x3d_nurbs_destroy(&nurbs);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        memcpy(nurbs.knots[i], axes[i]->knots, size);
        destination[i]->knots = nurbs.knots[i];
    }
    x3d_nurbs_destroy(&state->nurbs);
    state->nurbs = nurbs;
    commit_interpolator_replacement(workspace, state, bytes,
        (sulfur_vec2d){domains[0].x,domains[1].x}, (sulfur_vec2d){domains[0].y,domains[1].y}, 0);
    return SULFUR_STATUS_SUCCESS;
}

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
    sulfur_x3d_sensor_info info;
    uint32_t index, first, count, selected;
    sulfur_scene_drag drag;
    sulfur_vec3d translation, position, pivot;
    sulfur_quatd rotation, orientation, drag_axis;
    double angle;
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

enum { X3D_SCRIPT_REFERENCES = 16, X3D_SCRIPT_CREATED = 8, X3D_SCRIPT_ROUTES = 16 };
enum { X3D_NODE_CONSTANT = 256, X3D_ACCESS_CONSTANT = 260 };

struct x3d_script_access {
    sulfur_x3d_runtime *runtime;
    sulfur_embed_sandbox_broker *broker;
    uint32_t script;
    uint32_t references[X3D_SCRIPT_REFERENCES];
    sulfur_embed_value reference_tokens[X3D_SCRIPT_REFERENCES];
    uint32_t created[X3D_SCRIPT_CREATED], parent[X3D_SCRIPT_CREATED];
    sulfur_event_connection routes[X3D_SCRIPT_ROUTES];
    size_t count, console_bytes;
    bool direct;
};

struct x3d_runtime_node {
    sulfur_spatial_transform transform;
    sulfur_texture_transform texture;
    sulfur_scene_navigation navigation;
    sulfur_fog fog;
    sulfur_mesh_material material;
    sulfur_scene_light light;
    float acoustic_coefficients[4];
    bool acoustic_enabled, acoustic_edited;
    bool material_initialized, light_initialized, visible, script_started;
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
};

struct x3d_runtime_route {
    sulfur_x3d_route_info info;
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
    sulfur_x3d_audio_config config;
    struct x3d_audio_output outputs[X3D_AUDIO_LISTENER_LIMIT];
    size_t output_count, voice_capacity;
    sulfur_audio_renderer_group *renderers;
    bool capacity_reported;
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
    sulfur_x3d_script_config script_config;
    sulfur_x3d_script_permission_fn allow_script;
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

static void record_runtime_diagnostic(sulfur_x3d_runtime *root,const sulfur_x3d_document_diagnostic *diagnostic)
{
    enum { MAX_RUNTIME_DIAGNOSTICS = 64 };
    ++root->diagnostic_revision;
    if (root->runtime_diagnostics == NULL)
        root->runtime_diagnostics = calloc(MAX_RUNTIME_DIAGNOSTICS,sizeof(*root->runtime_diagnostics));
    if (accumulate_diagnostic(root->runtime_diagnostics,root->runtime_diagnostic_count,diagnostic)) return;
    if (root->runtime_diagnostics != NULL && root->runtime_diagnostic_count < MAX_RUNTIME_DIAGNOSTICS)
        root->runtime_diagnostics[root->runtime_diagnostic_count++] = *diagnostic;
    else if (root->runtime_diagnostic_omitted != SIZE_MAX) ++root->runtime_diagnostic_omitted;
}

static sulfur_x3d_document_diagnostic runtime_diagnostic_value(const sulfur_x3d_runtime *runtime,uint32_t index,
    sulfur_x3d_diagnostic_kind kind,const char *field,const char *effective,const char *reason)
{
    const struct x3d_route_node *route = &runtime->model->route_nodes[index];
    const sulfur_x3d_node *node = sulfur_x3d_get_node(route->document,route->document_node);
    sulfur_x3d_document_diagnostic diagnostic;
    conversion_diagnostic(&diagnostic,kind,node,field,reason);
    diagnostic_source_at(&diagnostic,route->document,node);
    if (effective != NULL) snprintf(diagnostic.effective_url,sizeof(diagnostic.effective_url),"%s",effective);
    return diagnostic;
}

static void runtime_diagnostic(sulfur_x3d_runtime *runtime,uint32_t index,sulfur_x3d_diagnostic_kind kind,
    const char *field,const char *effective,const char *reason)
{
    const sulfur_x3d_document_diagnostic diagnostic = runtime_diagnostic_value(runtime,index,kind,field,effective,reason);
    record_runtime_diagnostic(runtime->root,&diagnostic);
}

static void report_script(void *user,uint32_t index,sulfur_x3d_diagnostic_kind kind,
    const char *field,const char *source,const char *reason)
{
    sulfur_x3d_runtime *runtime = user;
    runtime_diagnostic(runtime,index,kind,field,source,reason);
    snprintf(runtime->root->script_error,sizeof(runtime->root->script_error),"Script %.155s %.155s",
        source != NULL ? source : "",reason);
}

static void report_script_result(void *user,uint32_t index,sulfur_x3d_diagnostic_kind kind,const char *field,
    const char *source,const char *reason,const char *callback,const char *stack,double timestamp,bool recovered)
{
    sulfur_x3d_runtime *runtime = user;
    sulfur_x3d_document_diagnostic diagnostic = runtime_diagnostic_value(runtime,index,kind,field,source,reason);
    if (callback != NULL) snprintf(diagnostic.callback,sizeof(diagnostic.callback),"%s",callback);
    if (stack != NULL) snprintf(diagnostic.stack,sizeof(diagnostic.stack),"%s",stack);
    diagnostic.timestamp = timestamp;
    diagnostic.has_timestamp = true;
    diagnostic.recovered = recovered;
    record_runtime_diagnostic(runtime->root,&diagnostic);
    if (!recovered)
        snprintf(runtime->root->script_error,sizeof(runtime->root->script_error),"Script %.155s %.155s",
            source != NULL ? source : "",reason);
}

static bool active_scope(const sulfur_x3d_runtime *runtime,uint32_t scope);
static void shutdown_scripts(sulfur_x3d_runtime *runtime,double time,bool retiring);
static sulfur_status refresh_import_routes(sulfur_x3d_runtime *runtime);
static sulfur_status route_endpoint(sulfur_x3d_runtime *runtime,uint32_t index,bool output,sulfur_event_endpoint *out);
static uint32_t runtime_route_field(const sulfur_x3d_runtime *runtime,const struct x3d_route_node *node,
    const char *name,bool output);

static sulfur_x3d_route_trace *trace_connection(sulfur_x3d_runtime *runtime,sulfur_event_connection connection)
{
    for (uint32_t i = 0; i < runtime->model->route_count; ++i) {
        if (runtime->routes[i].connection == connection && runtime->routes[i].info.status == SULFUR_X3D_ROUTE_ACTIVE)
            return &runtime->trace[i];
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted == NULL) continue;
        sulfur_x3d_route_trace *trace = trace_connection(mounted,connection);
        if (trace != NULL) return trace;
    }
    return NULL;
}

static size_t route_payload_bytes(const void *data, void *user)
{
    (void)user;
    const struct x3d_event_value *payload = data;
    if (payload->text != NULL) return strlen(payload->text)+1;
    if (payload->strings != NULL) return payload->bytes;
    if (payload->nodes != NULL) return payload->count*sizeof(*payload->nodes);
    return payload->values == NULL ? 0 :
        payload->count <= SIZE_MAX/sizeof(double) ? payload->count*sizeof(double) : SIZE_MAX;
}

static void destroy_route_payload(void *data, void *user)
{
    (void)user;
    struct x3d_event_value *payload = data;
    free((void *)payload->values);
    free((void *)payload->text);
    free((void *)payload->nodes);
    free((void *)payload->strings);
}

static sulfur_status copy_route_payload(void *destination, const void *source, void *user)
{
    (void)user;
    const struct x3d_event_value *from = source;
    struct x3d_event_value *to = destination;
    *to = *from;
    to->values = NULL;
    to->text = NULL;
    to->nodes = NULL;
    to->strings = NULL;
    if (from->nodes != NULL && from->count != 0) {
        const size_t bytes = from->count*sizeof(*from->nodes);
        uint32_t *nodes = malloc(bytes);
        if (nodes == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        memcpy(nodes,from->nodes,bytes);
        to->nodes = nodes;
    }
    if (from->strings != NULL && from->bytes != 0) {
        char *strings = malloc(from->bytes);
        if (strings == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        memcpy(strings,from->strings,from->bytes);
        to->strings = strings;
    }
    if (from->text != NULL) {
        to->text = strdup(from->text);
        if (to->text == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (from->values != NULL && from->count != 0) {
        const size_t size = route_payload_bytes(source,NULL);
        double *values = malloc(size);
        if (values == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        memcpy(values,from->values,size);
        to->values = values;
    }
    return SULFUR_STATUS_SUCCESS;
}

#define ROUTE_TYPE(type) [SULFUR_X3D_##type] = {sizeof(struct x3d_event_value),copy_route_payload,destroy_route_payload,NULL,route_payload_bytes}
static const sulfur_event_type route_payload_types[] = {
    ROUTE_TYPE(SFBOOL), ROUTE_TYPE(SFINT32), ROUTE_TYPE(SFTIME), ROUTE_TYPE(SFFLOAT),
    ROUTE_TYPE(SFVEC2F), ROUTE_TYPE(SFVEC3F), ROUTE_TYPE(SFROTATION), ROUTE_TYPE(SFCOLOR), ROUTE_TYPE(SFSTRING),
    ROUTE_TYPE(MFFLOAT), ROUTE_TYPE(MFVEC2F), ROUTE_TYPE(MFVEC3F), ROUTE_TYPE(MFSTRING),
    ROUTE_TYPE(SFNODE), ROUTE_TYPE(MFNODE), ROUTE_TYPE(MFBOOL),
    ROUTE_TYPE(SFDOUBLE), ROUTE_TYPE(SFVEC3D), ROUTE_TYPE(SFVEC4F), ROUTE_TYPE(SFCOLORRGBA), ROUTE_TYPE(SFIMAGE),
    ROUTE_TYPE(MFINT32), ROUTE_TYPE(MFDOUBLE), ROUTE_TYPE(MFVEC3D), ROUTE_TYPE(MFCOLOR), ROUTE_TYPE(MFCOLORRGBA),
    ROUTE_TYPE(MFROTATION), ROUTE_TYPE(MFVEC2D), ROUTE_TYPE(MFTIME),
    ROUTE_TYPE(SFVEC2D), ROUTE_TYPE(SFVEC4D), ROUTE_TYPE(MFVEC4F), ROUTE_TYPE(MFVEC4D),
    ROUTE_TYPE(SFMATRIX3F), ROUTE_TYPE(SFMATRIX3D), ROUTE_TYPE(SFMATRIX4F), ROUTE_TYPE(SFMATRIX4D),
    ROUTE_TYPE(MFMATRIX3F), ROUTE_TYPE(MFMATRIX3D), ROUTE_TYPE(MFMATRIX4F), ROUTE_TYPE(MFMATRIX4D),
    ROUTE_TYPE(MFIMAGE),
};
#undef ROUTE_TYPE

static sulfur_status emit_route_field(sulfur_x3d_runtime *runtime,uint32_t node,const char *name,
    double timestamp,const struct x3d_event_value *value)
{
    if (!active_scope(runtime,runtime->model->route_nodes[node].scope)) return SULFUR_STATUS_SUCCESS;
    for (uint32_t i = runtime->model->route_nodes[node].first_field; i != UINT32_MAX;
         i = runtime->model->route_fields[i].next) {
        if (runtime->fields[i].output != 0 && strcmp(runtime->model->route_fields[i].definition->name,name) == 0) {
            return sulfur_event_publish(runtime->events,runtime->fields[i].output,timestamp,value);
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status script_numbers(const double *numbers,size_t count,unsigned tuple,bool multiple,bool integral,
    bool boolean,sulfur_embed_value *value)
{
    if (count > 2048 || tuple == 0 || count%tuple != 0 || (!multiple && count != tuple))
        return SULFUR_STATUS_INVALID_RANGE;
    sulfur_embed_value elements[2048], rows[1024];
    for (size_t i = 0; i < count; ++i) {
        if (integral && !boolean && !(numbers[i] >= INT32_MIN && numbers[i] <= INT32_MAX))
            return SULFUR_STATUS_INVALID_ARGUMENT;
        elements[i] = boolean ? (sulfur_embed_value){.kind = SULFUR_EMBED_BOOL,.as.boolean = numbers[i] != 0} :
            integral ? (sulfur_embed_value){.kind = SULFUR_EMBED_I64,.as.i64 = (int32_t)numbers[i]} :
            (sulfur_embed_value){.kind = SULFUR_EMBED_F64,.as.f64 = numbers[i]};
    }
    const sulfur_embed_value *items = elements;
    size_t length = count;
    if (multiple && tuple > 1) {
        length = count/tuple;
        for (size_t i = 0; i < length; ++i)
            rows[i] = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,.as.array = {elements+i*tuple,tuple}};
        items = rows;
    }
    const sulfur_embed_value converted = !multiple && tuple == 1 ? elements[0] :
        (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,.as.array = {items,length}};
    return sulfur_embed_value_retain(&converted,value);
}

static sulfur_embed_value embed_string(const char *text)
{
    return (sulfur_embed_value){.kind = SULFUR_EMBED_STRING,.as.string = {text,strlen(text)}};
}

static size_t script_image_size(const double *values,size_t available)
{
    if (available < 3) return 0;
    for (unsigned i = 0; i < 3; ++i)
        if (!(values[i] >= 0 && values[i] <= INT32_MAX) || trunc(values[i]) != values[i]) return 0;
    const size_t width = (size_t)values[0], height = (size_t)values[1];
    const unsigned components = (unsigned)values[2];
    if (components > 4 || ((width == 0 || height == 0 || components == 0) &&
        (width != 0 || height != 0 || components != 0)) || (height != 0 && width > (available-3)/height)) return 0;
    const size_t size = 3+width*height;
    const uint32_t max = components == 4 ? UINT32_MAX : (1U << (8U*components))-1U;
    for (size_t i = 3; i < size; ++i) {
        const double sample = values[i];
        if (!(sample >= INT32_MIN && sample <= UINT32_MAX) || trunc(sample) != sample ||
            (uint32_t)(int64_t)sample > max) return 0;
    }
    return size;
}

static sulfur_status script_images(const double *values,size_t count,bool multiple,sulfur_embed_value *out)
{
    sulfur_embed_value samples[2048], images[2048/3];
    if (count > sizeof(samples)/sizeof(*samples)) return SULFUR_STATUS_INVALID_RANGE;
    size_t at = 0, used = 0;
    while (at < count) {
        const size_t size = script_image_size(values+at,count-at);
        if (size == 0 || (!multiple && size != count)) return SULFUR_STATUS_INVALID_ARGUMENT;
        for (size_t i = 0; i < size; ++i)
            samples[at+i] = (sulfur_embed_value){.kind = SULFUR_EMBED_I64,.as.i64 = (int64_t)values[at+i]};
        images[used++] = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,.as.array = {samples+at,size}};
        at += size;
    }
    if (!multiple && used == 0) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_embed_value result = multiple ? (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,
        .as.array = {images,used}} : images[0];
    return sulfur_embed_value_retain(&result,out);
}

static sulfur_status script_input_value(sulfur_x3d_field_type type,const struct x3d_event_value *payload,
    const struct x3d_script_access *access,sulfur_embed_value *value)
{
    if (type == SULFUR_X3D_SFSTRING) {
        const sulfur_embed_value text = embed_string(payload->text != NULL ? payload->text : "");
        return sulfur_embed_value_retain(&text,value);
    }
    if (type == SULFUR_X3D_MFSTRING) {
        sulfur_embed_value strings[512];
        if (payload->count > sizeof(strings)/sizeof(*strings)) return SULFUR_STATUS_INVALID_RANGE;
        const char *at = payload->strings;
        for (size_t i = 0; i < payload->count; ++i) {
            strings[i] = embed_string(at);
            at += strings[i].as.string.size+1;
        }
        const sulfur_embed_value array = {.kind = SULFUR_EMBED_ARRAY,.as.array = {strings,payload->count}};
        return sulfur_embed_value_retain(&array,value);
    }
    if (type == SULFUR_X3D_SFIMAGE || type == SULFUR_X3D_MFIMAGE)
        return script_images(payload->values != NULL ? payload->values : payload->scalar,payload->count,
            type == SULFUR_X3D_MFIMAGE,value);
    if (type == SULFUR_X3D_SFNODE || type == SULFUR_X3D_MFNODE) {
        sulfur_embed_value tokens[X3D_SCRIPT_REFERENCES] = {0};
        if (payload->count > X3D_SCRIPT_REFERENCES || (payload->count != 0 && payload->nodes == NULL) ||
            (type == SULFUR_X3D_SFNODE && payload->count > 1)) return SULFUR_STATUS_INVALID_RANGE;
        for (size_t i = 0; i < payload->count; ++i) {
            if (payload->nodes[i] == UINT32_MAX) continue;
            size_t reference = 0;
            while (reference < access->count &&
                access->runtime->model->route_nodes[access->references[reference]].definition != payload->nodes[i]) ++reference;
            if (reference == access->count) return SULFUR_STATUS_UNSUPPORTED;
            tokens[i] = access->reference_tokens[reference];
        }
        const sulfur_embed_value list = {.kind = SULFUR_EMBED_ARRAY,.as.array = {tokens,payload->count}};
        return sulfur_embed_value_retain(type == SULFUR_X3D_SFNODE ? &tokens[0] : &list,value);
    }
    bool multiple,integral,color;
    const bool boolean = type == SULFUR_X3D_SFBOOL || type == SULFUR_X3D_MFBOOL;
    const unsigned tuple = x3d_numeric_field_shape(type,&multiple,&integral,&color);
    return script_numbers(payload->values != NULL ? payload->values : payload->scalar,payload->count,
        boolean ? 1 : tuple,boolean ? type == SULFUR_X3D_MFBOOL : multiple,integral,boolean,value);
}

static bool script_number(const sulfur_embed_value *value,bool integer,bool color,bool boolean,double *out)
{
    if (boolean) {
        if (value->kind != SULFUR_EMBED_BOOL) return false;
        *out = value->as.boolean;
        return true;
    }
    if (integer) {
        int64_t result;
        if (sulfur_embed_value_to_i64(value,&result) != SULFUR_STATUS_SUCCESS || result < INT32_MIN || result > INT32_MAX)
            return false;
        *out = (double)result;
        return true;
    }
    return sulfur_embed_value_to_f64(value,out) == SULFUR_STATUS_SUCCESS &&
        isfinite(*out) && (!color || (*out >= 0 && *out <= 1));
}

static bool script_text(const sulfur_embed_value *value)
{
    return value->kind == SULFUR_EMBED_STRING &&
        memchr(value->as.string.data,'\0',value->as.string.size) == NULL;
}

static uint64_t script_token_id(const struct x3d_script_access *access,const sulfur_embed_value *value);

static sulfur_status script_send_value(sulfur_x3d_runtime *runtime,uint32_t field,const sulfur_embed_value *value,
    const struct x3d_script_access *access,double time,bool output)
{
    sulfur_event_endpoint endpoint = runtime->fields[field].output;
    if (output && endpoint == 0) return SULFUR_STATUS_SUCCESS;
    if (!output) {
        const sulfur_status status = route_endpoint(runtime,field,false,&endpoint);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    const sulfur_x3d_field_type type = runtime->model->route_fields[field].definition->type;
    struct x3d_event_value payload = {0};
    double samples[2048];
    char strings[8192];
    uint32_t nodes[X3D_SCRIPT_REFERENCES];
    if (type == SULFUR_X3D_SFSTRING) {
        if (!script_text(value)) return SULFUR_STATUS_INVALID_ARGUMENT;
        payload.text = value->as.string.data;
    } else if (type == SULFUR_X3D_MFSTRING) {
        if (value->kind != SULFUR_EMBED_ARRAY) return SULFUR_STATUS_INVALID_ARGUMENT;
        payload.strings = strings;
        payload.count = value->as.array.count;
        for (size_t i = 0; i < payload.count; ++i) {
            const sulfur_embed_value *item = &value->as.array.items[i];
            if (!script_text(item) || item->as.string.size >= sizeof(strings)-payload.bytes)
                return SULFUR_STATUS_INVALID_ARGUMENT;
            memcpy(strings+payload.bytes,item->as.string.data,item->as.string.size+1);
            payload.bytes += item->as.string.size+1;
        }
    } else if (type == SULFUR_X3D_SFNODE || type == SULFUR_X3D_MFNODE) {
        const bool multiple = type == SULFUR_X3D_MFNODE;
        if (multiple && value->kind != SULFUR_EMBED_ARRAY) return SULFUR_STATUS_INVALID_ARGUMENT;
        payload.count = multiple ? value->as.array.count : 1;
        if (payload.count > X3D_SCRIPT_REFERENCES || access == NULL) return SULFUR_STATUS_INVALID_RANGE;
        for (size_t i = 0; i < payload.count; ++i) {
            const sulfur_embed_value *handle = multiple ? &value->as.array.items[i] : value;
            if (handle->kind == SULFUR_EMBED_NULL) {
                nodes[i] = UINT32_MAX;
                continue;
            }
            const uint64_t reference = script_token_id(access,handle);
            if (reference == 0) return SULFUR_STATUS_UNSUPPORTED;
            nodes[i] = reference > UINT64_MAX-X3D_SCRIPT_CREATED ? access->created[UINT64_MAX-reference] :
                reference <= access->count ? runtime->model->route_nodes[access->references[reference-1]].definition : UINT32_MAX;
            if (nodes[i] == UINT32_MAX) return SULFUR_STATUS_UNSUPPORTED;
        }
        payload.nodes = nodes;
    } else if (type == SULFUR_X3D_SFIMAGE || type == SULFUR_X3D_MFIMAGE) {
        if (value->kind != SULFUR_EMBED_ARRAY) return SULFUR_STATUS_INVALID_ARGUMENT;
        const bool multiple = type == SULFUR_X3D_MFIMAGE;
        const size_t rows = multiple ? value->as.array.count : 1;
        for (size_t i = 0; i < rows; ++i) {
            const sulfur_embed_value *image = multiple ? &value->as.array.items[i] : value;
            if (image->kind != SULFUR_EMBED_ARRAY || image->as.array.count < 3 ||
                image->as.array.count > sizeof(samples)/sizeof(*samples)-payload.count)
                return SULFUR_STATUS_INVALID_RANGE;
            double *pixels = samples+payload.count;
            for (size_t j = 0; j < image->as.array.count; ++j) {
                int64_t pixel;
                if (sulfur_embed_value_to_i64(&image->as.array.items[j],&pixel) != SULFUR_STATUS_SUCCESS ||
                    pixel < INT32_MIN || pixel > UINT32_MAX) return SULFUR_STATUS_INVALID_ARGUMENT;
                pixels[j] = (double)pixel;
            }
            if (script_image_size(pixels,image->as.array.count) != image->as.array.count)
                return SULFUR_STATUS_INVALID_ARGUMENT;
            payload.count += image->as.array.count;
        }
        if (payload.count > sizeof(payload.scalar)/sizeof(*payload.scalar)) payload.values = samples;
        else memcpy(payload.scalar,samples,payload.count*sizeof(*samples));
    } else {
        bool multiple,integer,color;
        unsigned tuple = x3d_numeric_field_shape(type,&multiple,&integer,&color);
        const bool boolean = type == SULFUR_X3D_SFBOOL || type == SULFUR_X3D_MFBOOL;
        if (boolean) {
            tuple = 1;
            multiple = type == SULFUR_X3D_MFBOOL;
        }
        if (tuple == 0 || ((multiple || tuple > 1) && value->kind != SULFUR_EMBED_ARRAY))
            return SULFUR_STATUS_INVALID_ARGUMENT;
        const size_t rows = multiple ? value->as.array.count : 1;
        if (rows > sizeof(samples)/sizeof(*samples)/tuple)
            return SULFUR_STATUS_INVALID_RANGE;
        for (size_t i = 0; i < rows; ++i) {
            const sulfur_embed_value *item = multiple ? &value->as.array.items[i] : value;
            if (tuple > 1 && (item->kind != SULFUR_EMBED_ARRAY || item->as.array.count != tuple))
                return SULFUR_STATUS_INVALID_ARGUMENT;
            for (unsigned j = 0; j < tuple; ++j) {
                if (!script_number(tuple == 1 ? item : &item->as.array.items[j],integer,color,boolean,&samples[i*tuple+j]))
                    return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        payload.count = rows*tuple;
        if (payload.count > sizeof(payload.scalar)/sizeof(*payload.scalar)) payload.values = samples;
        else memcpy(payload.scalar,samples,payload.count*sizeof(*samples));
    }
    return output ? sulfur_event_publish(runtime->events,endpoint,time,&payload) :
        sulfur_event_send(runtime->events,endpoint,time,&payload);
}

static sulfur_status script_output(void *user,uint32_t node,const char *name,const sulfur_embed_value *value,double time)
{
    sulfur_x3d_runtime *runtime = user;
    for (uint32_t i = runtime->model->route_nodes[node].first_field; i != UINT32_MAX;
        i = runtime->model->route_fields[i].next) {
        const sulfur_x3d_field_definition *field = runtime->model->route_fields[i].definition;
        if (strcmp(field->name,name) == 0 && route_access(field,true))
            return script_send_value(runtime,i,value,runtime->nodes[node].script_access,time,
                strcmp(name,"url") != 0 && !(runtime->model->route_nodes[node].major >= 4 && strcmp(name,"load") == 0));
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

static sulfur_status script_default(const sulfur_x3d_field_definition *definition,const char *raw,
    sulfur_embed_value *result)
{
    const sulfur_x3d_field_type type = definition->type;
    bool multiple,integer,color;
    unsigned tuple = x3d_numeric_field_shape(type,&multiple,&integer,&color);
    if (type == SULFUR_X3D_SFNODE || type == SULFUR_X3D_MFNODE)
        return SULFUR_STATUS_SUCCESS;
    if (type == SULFUR_X3D_SFIMAGE || type == SULFUR_X3D_MFIMAGE) {
        const bool multi = type == SULFUR_X3D_MFIMAGE;
        sulfur_x3d_field *parsed;
        sulfur_status status = sulfur_x3d_field_parse(type,raw != NULL ? raw : multi ? "" : "0 0 0",2048,&parsed);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        const size_t images = multi ? parsed->count : 1;
        double packed[2048];
        size_t used = 0;
        for (size_t i = 0; i < images; ++i) {
            const sulfur_x3d_image_field *image = multi ? &parsed->value.images[i] : &parsed->value.image;
            packed[used++] = image->width;
            packed[used++] = image->height;
            packed[used++] = image->components;
            for (size_t j = 0; j < (size_t)image->width*image->height; ++j)
                packed[used++] = image->pixels[j];
        }
        status = script_images(packed,used,multi,result);
        sulfur_x3d_field_destroy(parsed);
        return status;
    }
    const bool boolean = type == SULFUR_X3D_SFBOOL || type == SULFUR_X3D_MFBOOL;
    if (raw == NULL) {
        double zero[16] = {0};
        if (type == SULFUR_X3D_SFSTRING) {
            *result = embed_string("");
            return SULFUR_STATUS_SUCCESS;
        }
        if (type == SULFUR_X3D_MFSTRING || type == SULFUR_X3D_MFBOOL || multiple) {
            *result = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY};
            return SULFUR_STATUS_SUCCESS;
        }
        if (type == SULFUR_X3D_SFROTATION) zero[2] = 1;
        if (type == SULFUR_X3D_SFTIME) zero[0] = -1;
        if (tuple == 9 || tuple == 16)
            for (unsigned i = 0; i < tuple; i += tuple == 9 ? 4 : 5) zero[i] = 1;
        tuple = boolean ? 1 : tuple;
        return script_numbers(zero,tuple,tuple,false,integer,boolean,result);
    }
    sulfur_x3d_field *parsed = NULL;
    sulfur_status status = sulfur_x3d_field_parse(type,raw,2048,&parsed);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (type == SULFUR_X3D_SFSTRING) {
        const sulfur_embed_value value = embed_string(parsed->value.strings[0]);
        status = sulfur_embed_value_retain(&value,result);
    } else if (type == SULFUR_X3D_MFSTRING) {
        sulfur_embed_value items[2048];
        for (size_t i = 0; i < parsed->count; ++i) items[i] = embed_string(parsed->value.strings[i]);
        const sulfur_embed_value array = {.kind = SULFUR_EMBED_ARRAY,.as.array = {items,parsed->count}};
        status = sulfur_embed_value_retain(&array,result);
    } else {
        double numeric[2048];
        const size_t count = parsed->count*parsed->tuple_size;
        if (count > sizeof(numeric)/sizeof(*numeric)) status = SULFUR_STATUS_INVALID_RANGE;
        else {
            const double *numbers = parsed->value.numbers;
            if (boolean || integer) {
                numbers = numeric;
                for (size_t i = 0; i < count; ++i) {
                    numeric[i] = type == SULFUR_X3D_SFBOOL ? parsed->value.boolean :
                        type == SULFUR_X3D_MFBOOL ? parsed->value.booleans[i] : parsed->value.integers[i];
                }
            }
            status = script_numbers(numbers,count,parsed->tuple_size,multiple || type == SULFUR_X3D_MFBOOL,
                integer,boolean,result);
        }
    }
    sulfur_x3d_field_destroy(parsed);
    return status;
}

static const sulfur_x3d_node *script_field_declaration(const sulfur_x3d_document *document,
    const sulfur_x3d_node *source,const char *name)
{
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document,source->first_child); child != NULL;
        child = sulfur_x3d_get_node(document,child->next_sibling)) {
        if (strcmp(child->type,"field") != 0) continue;
        const sulfur_x3d_field *field = sulfur_x3d_find_field(document,child->id,"name");
        if (field != NULL && strcmp(field->raw,name) == 0) return child;
    }
    return NULL;
}

static sulfur_status script_token(struct x3d_script_access *access,uint64_t id,sulfur_embed_value *value)
{
    sulfur_embed_sandbox_handle handle;
    sulfur_status status = sulfur_embed_sandbox_broker_issue(access->broker,SULFUR_EXECUTION_SCENE,id,&handle);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    static const char digits[] = "0123456789abcdef";
    char text[2*sizeof(handle.bytes)+1];
    for (size_t i = 0; i < sizeof(handle.bytes); ++i) {
        text[2*i] = digits[handle.bytes[i] >> 4U];
        text[2*i+1] = digits[handle.bytes[i] & 15U];
    }
    text[sizeof(text)-1] = '\0';
    const sulfur_embed_value token = embed_string(text);
    status = sulfur_embed_value_retain(&token,value);
    return status;
}

static uint64_t script_token_id(const struct x3d_script_access *access,const sulfur_embed_value *value)
{
    sulfur_embed_sandbox_handle handle;
    if (!script_text(value) || value->as.string.size != 2*sizeof(handle.bytes)) return 0;
    for (size_t i = 0; i < sizeof(handle.bytes); ++i) {
        unsigned code = 0;
        for (unsigned j = 0; j < 2; ++j) {
            const char c = value->as.string.data[2*i+j];
            if (c >= '0' && c <= '9') code = 16U*code+(unsigned)(c-'0');
            else if (c >= 'a' && c <= 'f') code = 16U*code+(unsigned)(c-'a'+10);
            else return 0;
        }
        handle.bytes[i] = (unsigned char)code;
    }
    uint64_t id = 0;
    const sulfur_embed_value token = {.kind = SULFUR_EMBED_BYTES,.as.bytes = {handle.bytes,sizeof(handle.bytes)}};
    (void)sulfur_embed_sandbox_broker_resolve(access->broker,SULFUR_EXECUTION_SCENE,&token,&id);
    return id;
}

static sulfur_status script_read_transform(const sulfur_x3d_runtime *runtime,uint32_t node,const char *name,
    sulfur_embed_value *value)
{
    const struct x3d_runtime_node *current = &runtime->nodes[node];
    const sulfur_spatial_transform *transform = &current->transform;
    sulfur_vec3d vector;
    if (strcmp(name,"visible") == 0) {
        *value = (sulfur_embed_value){.kind = SULFUR_EMBED_BOOL,.as.boolean = current->visible};
        return SULFUR_STATUS_SUCCESS;
    }
    if (runtime->model->route_nodes[node].kind != ROUTE_TRANSFORM) return SULFUR_STATUS_UNSUPPORTED;
    if (strcmp(name,"translation") == 0) vector = transform->translation;
    else if (strcmp(name,"center") == 0) vector = transform->center;
    else if (strcmp(name,"scale") == 0) vector = transform->scale;
    else {
        const bool rotation = strcmp(name,"rotation") == 0;
        if (!rotation && strcmp(name,"scaleOrientation") != 0) return SULFUR_STATUS_UNSUPPORTED;
        double angle;
        const sulfur_status status = sulfur_quatd_to_axis_angle(rotation ? transform->rotation :
            transform->scale_orientation,&vector,&angle);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        const double values[] = {vector.x,vector.y,vector.z,angle/runtime->model->route_nodes[node].angle_unit};
        return script_numbers(values,4,4,false,false,false,value);
    }
    const double values[] = {vector.x,vector.y,vector.z};
    return script_numbers(values,3,3,false,false,false,value);
}

static sulfur_status script_read_field(sulfur_x3d_runtime *runtime,uint32_t index,const char *name,
    sulfur_embed_value *value)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    if (node->interpolator == UINT32_MAX) return script_read_transform(runtime,index,name,value);
    const struct x3d_interpolator *source = runtime->model->interpolators[node->interpolator];
    if ((source->info.output_field != NULL && strcmp(name,source->info.output_field) == 0) ||
        (source->info.normal_field != NULL && strcmp(name,source->info.normal_field) == 0)) {
        const uint32_t slot = node->interpolator;
        sulfur_x3d_interpolator_result latest;
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        if (runtime->interpolation != NULL) {
            if (!runtime->interpolation->states[slot].initialized)
                status = x3d_evaluate_interpolator(source,runtime->interpolation,(sulfur_vec2f){0},0,true);
            latest = runtime->interpolation->states[slot].result;
        } else status = sulfur_x3d_interpolator_get_result(runtime->model,runtime->instance,slot,&latest);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (source->info.normal_field != NULL && strcmp(name,source->info.normal_field) == 0)
            return script_numbers((double[]){latest.normal.x,latest.normal.y,latest.normal.z},3,3,false,false,false,value);
        double numbers[2048];
        const size_t count = (size_t)latest.count*latest.components;
        if (count > sizeof(numbers)/sizeof(*numbers)) return SULFUR_STATUS_INVALID_RANGE;
        for (size_t i = 0; i < count; ++i) numbers[i] = latest.values[i];
        bool multiple, integer, color;
        const unsigned tuple = x3d_numeric_field_shape(latest.type,&multiple,&integer,&color);
        return script_numbers(numbers,count,tuple,multiple,integer,false,value);
    }
    const bool keys = strcmp(name,"key") == 0;
    if (!keys && strcmp(name,"keyValue") != 0) return SULFUR_STATUS_UNSUPPORTED;
    const unsigned slot = keys ? 0 : 1;
    const unsigned tuple = keys ? 1 : source->type->components;
    const struct x3d_interpolator_state *state = runtime->interpolation != NULL ?
        &runtime->interpolation->states[node->interpolator] : NULL;
    const bool edited = state != NULL && state->has_authored_edit[slot];
    const double *samples = edited ? state->authored_edits[slot] : keys ? source->authored.keys : source->authored.values;
    const size_t count = edited ? state->authored_edit_counts[slot] :
        keys ? source->authored.key_count : source->authored.value_count;
    return script_numbers(samples,count*tuple,tuple,true,false,false,value);
}

static sulfur_status script_connect(struct x3d_script_access *access,const sulfur_embed_value *args,
    uint32_t from,sulfur_embed_value *result)
{
    sulfur_x3d_runtime *runtime = access->runtime;
    const uint64_t destination = script_token_id(access,&args[2]);
    if (destination == 0 || destination > access->count || !script_text(&args[1]) || !script_text(&args[3]))
        return SULFUR_STATUS_UNSUPPORTED;
    const uint32_t to = access->references[destination-1];
    const struct x3d_route_node *nodes = runtime->model->route_nodes;
    const uint32_t output = runtime_route_field(runtime,&nodes[from],args[1].as.string.data,true);
    const uint32_t input = runtime_route_field(runtime,&nodes[to],args[3].as.string.data,false);
    if (output == UINT32_MAX || input == UINT32_MAX ||
        runtime->model->route_fields[output].definition->type != runtime->model->route_fields[input].definition->type)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_event_endpoint source,target;
    size_t slot = 0;
    while (slot < X3D_SCRIPT_ROUTES && access->routes[slot] != 0) ++slot;
    if (slot == X3D_SCRIPT_ROUTES) return SULFUR_STATUS_RESOURCE_BUSY;
    sulfur_status status = route_endpoint(runtime,output,true,&source);
    if (status == SULFUR_STATUS_SUCCESS) status = route_endpoint(runtime,input,false,&target);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_event_connection connection;
    status = sulfur_event_connect_new(runtime->events,source,target,&connection);
    if (status == SULFUR_STATUS_SUCCESS) {
        access->routes[slot] = connection;
        *result = (sulfur_embed_value){.kind = SULFUR_EMBED_U64,.as.u64 = connection};
    }
    return status;
}

static sulfur_status script_create_node(struct x3d_script_access *access,const sulfur_embed_value *type,
    uint32_t parent,sulfur_embed_value *result)
{
    if (!script_text(type) || !token_in("Group Transform",type->as.string.data)) return SULFUR_STATUS_UNSUPPORTED;
    sulfur_x3d_runtime *runtime = access->runtime;
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    if (sulfur_scene_definition_slots(asset) >= runtime->root->model->composition_limits.max_definitions)
        return SULFUR_STATUS_RESOURCE_BUSY;
    size_t slot = 0;
    while (slot < X3D_SCRIPT_CREATED && access->created[slot] != UINT32_MAX) ++slot;
    if (slot == X3D_SCRIPT_CREATED) return SULFUR_STATUS_RESOURCE_BUSY;
    const sulfur_scene_node node = sulfur_scene_node_default();
    uint32_t created;
    sulfur_status status = sulfur_scene_instance_add_definition(runtime->instance,&node,&created);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = script_token(access,UINT64_MAX-slot,result);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_scene_instance_add_definition_children(runtime->instance,parent,&created,1);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_embed_sandbox_broker_revoke(access->broker,SULFUR_EXECUTION_SCENE,UINT64_MAX-slot);
        (void)sulfur_scene_instance_remove_definition(runtime->instance,created);
        sulfur_embed_value_release(result);
    } else {
        access->created[slot] = created;
        access->parent[slot] = parent;
    }
    return status;
}

static sulfur_status script_remove_node(struct x3d_script_access *access,size_t slot)
{
    sulfur_scene_instance *instance = access->runtime->instance;
    const uint32_t definition = access->created[slot];
    const uint32_t parent = access->parent[slot];
    sulfur_status status = sulfur_scene_instance_remove_definition_children(instance,parent,&definition,1);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_remove_definition(instance,definition);
        if (status != SULFUR_STATUS_SUCCESS)
            (void)sulfur_scene_instance_add_definition_children(instance,parent,&definition,1);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        access->created[slot] = UINT32_MAX;
        sulfur_embed_sandbox_broker_revoke(access->broker,SULFUR_EXECUTION_SCENE,UINT64_MAX-slot);
    }
    return status;
}

static void destroy_script_state(struct x3d_runtime_node *node)
{
    struct x3d_script_access *access = node->script_access;
    if (access == NULL) return;
    sulfur_x3d_runtime *runtime = access->runtime;
    x3d_script_destroy(node->script);
    node->script = NULL;
    node->script_access = NULL;
    --runtime->root->scripts;
    for (size_t i = 0; i < X3D_SCRIPT_ROUTES; ++i) {
        if (access->routes[i] != 0) (void)sulfur_event_disconnect(runtime->events,access->routes[i]);
    }
    for (size_t i = 0; i < X3D_SCRIPT_CREATED; ++i) {
        if (access->created[i] != UINT32_MAX) (void)script_remove_node(access,i);
    }
    for (size_t i = 0; i < access->count; ++i) sulfur_embed_value_release(&access->reference_tokens[i]);
    sulfur_embed_sandbox_broker_destroy(access->broker);
    free(access);
}

static bool script_tuple(const sulfur_embed_value *value,double *components,size_t length)
{
    if (value->kind != SULFUR_EMBED_ARRAY || value->as.array.count != length) return false;
    for (size_t i = 0; i < length; ++i)
        if (!script_number(&value->as.array.items[i],false,false,false,&components[i])) return false;
    return true;
}

static sulfur_status script_rotation(const char *method,const sulfur_embed_value *args,size_t count,
    sulfur_embed_value *result)
{
    double components[4];
    if (!script_tuple(args,components,4)) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_quatd first, second, rotation;
    sulfur_status status = sulfur_quatd_from_axis_angle((sulfur_vec3d){components[0],components[1],components[2]},
        components[3],&first);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (count == 1 && strcmp(method,"inverse") == 0) {
        status = sulfur_quatd_inverse(first,&rotation);
    } else {
        if (count < 2 || !script_tuple(&args[1],components,4)) return SULFUR_STATUS_INVALID_ARGUMENT;
        status = sulfur_quatd_from_axis_angle((sulfur_vec3d){components[0],components[1],components[2]},components[3],&second);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (count == 2 && strcmp(method,"multiply") == 0) rotation = sulfur_quatd_mul(first,second);
        else if (count == 3 && strcmp(method,"slerp") == 0) {
            double amount;
            if (!script_number(&args[2],false,false,false,&amount) || amount < 0 || amount > 1)
                return SULFUR_STATUS_INVALID_ARGUMENT;
            status = sulfur_quatd_slerp(first,second,amount,&rotation);
        } else return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_vec3d axis;
    double angle;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_quatd_to_axis_angle(rotation,&axis,&angle);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    return script_numbers((double[]){axis.x,axis.y,axis.z,angle},4,4,false,false,false,result);
}

static sulfur_status script_vector(const sulfur_embed_value *args,size_t count,sulfur_embed_value *result)
{
    if (count < 2 || count > 3 || !script_text(args) || args[1].kind != SULFUR_EMBED_ARRAY)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    const char *method = args[0].as.string.data;
    const size_t width = args[1].as.array.count;
    double first[4] = {0}, second[4] = {0};
    if (width < 2 || width > 4 || !script_tuple(&args[1],first,width)) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_vec4d a = {first[0],first[1],first[2],first[3]};
    sulfur_vec4d v = {0};
    if (count == 2) {
        if (strcmp(method,"length") == 0) {
            *result = (sulfur_embed_value){.kind = SULFUR_EMBED_F64,.as.f64 = sulfur_vec4d_length(a)};
            return SULFUR_STATUS_SUCCESS;
        }
        if (strcmp(method,"negate") == 0) v = sulfur_vec4d_scale(a,-1);
        else if (strcmp(method,"normalize") == 0) {
            if (sulfur_vec4d_length_sq(a) != 0 && sulfur_vec4d_normalize(a,&v) != SULFUR_STATUS_SUCCESS)
                return SULFUR_STATUS_INVALID_ARGUMENT;
        } else return SULFUR_STATUS_INVALID_ARGUMENT;
    } else if (token_in("multiply divide",method)) {
        double factor;
        if (!script_number(&args[2],false,false,false,&factor)) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (strcmp(method,"divide") == 0) {
            if (factor == 0) return SULFUR_STATUS_INVALID_ARGUMENT;
            factor = 1/factor;
        }
        v = sulfur_vec4d_scale(a,factor);
    } else {
        if (!script_tuple(&args[2],second,width)) return SULFUR_STATUS_INVALID_ARGUMENT;
        const sulfur_vec4d b = {second[0],second[1],second[2],second[3]};
        if (strcmp(method,"add") == 0) v = sulfur_vec4d_add(a,b);
        else if (strcmp(method,"subtract") == 0) v = sulfur_vec4d_sub(a,b);
        else if (strcmp(method,"dot") == 0) {
            *result = (sulfur_embed_value){.kind = SULFUR_EMBED_F64,.as.f64 = sulfur_vec4d_dot(a,b)};
            return SULFUR_STATUS_SUCCESS;
        } else if (width == 3 && strcmp(method,"cross") == 0) {
            const sulfur_vec3d cross = sulfur_vec3d_cross((sulfur_vec3d){a.x,a.y,a.z},(sulfur_vec3d){b.x,b.y,b.z});
            v = (sulfur_vec4d){cross.x,cross.y,cross.z,0};
        } else return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return script_numbers((double[]){v.x,v.y,v.z,v.w},width,(unsigned)width,false,false,false,result);
}

static sulfur_status script_matrix(const sulfur_embed_value *args,size_t count,sulfur_embed_value *result)
{
    if (count < 2 || count > 3 || !script_text(args) || args[1].kind != SULFUR_EMBED_ARRAY)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    const char *method = args[0].as.string.data;
    const size_t width = args[1].as.array.count;
    double first[16], second[16];
    const bool left = strcmp(method,"multLeft") == 0;
    if ((width != 9 && width != 16) || !script_tuple(&args[1],first,width)) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (count == 3 && token_in("multVecMatrix multMatrixVec",method)) {
        const bool row = strcmp(method,"multVecMatrix") == 0;
        if (width == 9) {
            sulfur_mat3d matrix;
            memcpy(matrix.m,first,sizeof(matrix.m));
            if (!script_tuple(&args[2],second,2)) return SULFUR_STATUS_INVALID_ARGUMENT;
            const sulfur_vec3d point = sulfur_mat3d_mul_vec(row ? sulfur_mat3d_transpose(matrix) : matrix,
                (sulfur_vec3d){second[0],second[1],1});
            if (point.z == 0 || !isfinite(point.z)) return SULFUR_STATUS_INVALID_ARGUMENT;
            return script_numbers((double[]){point.x/point.z,point.y/point.z},2,2,false,false,false,result);
        }
        sulfur_mat4d matrix;
        memcpy(matrix.m,first,sizeof(matrix.m));
        if (!script_tuple(&args[2],second,3)) return SULFUR_STATUS_INVALID_ARGUMENT;
        sulfur_vec3d point;
        const sulfur_status status = sulfur_transform_point_f64(row ? sulfur_mat4d_transpose(matrix) : matrix,
            (sulfur_vec3d){second[0],second[1],second[2]},&point);
        return status == SULFUR_STATUS_SUCCESS ?
            script_numbers((double[]){point.x,point.y,point.z},3,3,false,false,false,result) : status;
    }
    if ((count == 3 && (!token_in("multLeft multRight",method) || !script_tuple(&args[2],second,width))) ||
        (count == 2 && !token_in("inverse transpose",method))) return SULFUR_STATUS_INVALID_ARGUMENT;
    const bool transpose = strcmp(method,"transpose") == 0;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (width == 9) {
        sulfur_mat3d a, b, m;
        memcpy(a.m,first,sizeof(a.m));
        if (count == 3) {
            memcpy(b.m,second,sizeof(b.m));
            m = left ? sulfur_mat3d_mul(b,a) : sulfur_mat3d_mul(a,b);
        } else if (transpose) m = sulfur_mat3d_transpose(a);
        else status = sulfur_mat3d_inverse(a,&m);
        if (status == SULFUR_STATUS_SUCCESS) memcpy(first,m.m,sizeof(m.m));
    } else {
        sulfur_mat4d a, b, m;
        memcpy(a.m,first,sizeof(a.m));
        if (count == 3) {
            memcpy(b.m,second,sizeof(b.m));
            m = left ? sulfur_mat4d_mul(b,a) : sulfur_mat4d_mul(a,b);
        } else if (transpose) m = sulfur_mat4d_transpose(a);
        else status = sulfur_mat4d_inverse(a,&m);
        if (status == SULFUR_STATUS_SUCCESS) memcpy(first,m.m,sizeof(m.m));
    }
    return status == SULFUR_STATUS_SUCCESS ? script_numbers(first,width,(unsigned)width,false,false,false,result) : status;
}

static sulfur_status script_matrix_transform(const sulfur_embed_value *arguments,size_t count,sulfur_embed_value *result)
{
    if (count > 5) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_spatial_transform transform = {.scale = {1,1,1},.rotation = {0,0,0,1},.scale_orientation = {0,0,0,1}};
    sulfur_vec3d *const vectors[] = {&transform.translation,NULL,&transform.scale,NULL,&transform.center};
    for (size_t i = 0; i < count; ++i) {
        if (arguments[i].kind == SULFUR_EMBED_NULL) continue;
        double components[4];
        if (!script_tuple(&arguments[i],components,vectors[i] != NULL ? 3 : 4)) return SULFUR_STATUS_INVALID_ARGUMENT;
        const sulfur_vec3d vector = {components[0],components[1],components[2]};
        if (vectors[i] != NULL) *vectors[i] = vector;
        else if (components[3] != 0) {
            sulfur_quatd *rotation = i == 1 ? &transform.rotation : &transform.scale_orientation;
            const sulfur_status status = sulfur_quatd_from_axis_angle(vector,components[3],rotation);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    sulfur_mat4d matrix;
    const sulfur_status status = sulfur_transform_spatial_f64(&transform,&matrix);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const sulfur_mat4d rows = sulfur_mat4d_transpose(matrix);
    return script_numbers(rows.m,16,16,false,false,false,result);
}

static sulfur_status script_math(const sulfur_embed_value *args,size_t count,sulfur_embed_value *result)
{
    if (count < 2 || count > 4 || !script_text(args)) return SULFUR_STATUS_INVALID_ARGUMENT;
    const char *name = args[0].as.string.data;
    if (token_in("inverse multiply slerp",name)) return script_rotation(name,args+1,count-1,result);
    if (!token_in("multVec fromDirections",name)) return script_vector(args,count,result);
    if (count != 3) return SULFUR_STATUS_INVALID_ARGUMENT;
    const bool rotate = strcmp(name,"multVec") == 0;
    double first[4] = {0}, second[3];
    if (!script_tuple(&args[1],first,rotate ? 4 : 3) || !script_tuple(&args[2],second,3))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_vec3d a = {first[0],first[1],first[2]}, b = {second[0],second[1],second[2]};
    sulfur_quatd rotation = sulfur_quatd_identity();
    sulfur_vec3d value;
    if (rotate) {
        if ((first[3] != 0 && sulfur_quatd_from_axis_angle(a,first[3],&rotation) != SULFUR_STATUS_SUCCESS) ||
            sulfur_quatd_rotate_vec3(rotation,b,&value) != SULFUR_STATUS_SUCCESS) return SULFUR_STATUS_INVALID_ARGUMENT;
        return script_numbers((double[]){value.x,value.y,value.z},3,3,false,false,false,result);
    }
    double angle;
    if (sulfur_quatd_from_directions(a,b,&rotation) != SULFUR_STATUS_SUCCESS ||
        sulfur_quatd_to_axis_angle(rotation,&value,&angle) != SULFUR_STATUS_SUCCESS) return SULFUR_STATUS_INVALID_ARGUMENT;
    return script_numbers((double[]){value.x,value.y,value.z,angle},4,4,false,false,false,result);
}

static sulfur_status script_access_call(sulfur_embed_context *context,void *object,const sulfur_embed_value *arguments,
    size_t count,sulfur_embed_value *result,sulfur_embed_diagnostic *diagnostic,void *user)
{
    (void)context;
    (void)object;
    (void)count;
    (void)diagnostic;
    struct x3d_script_access *access = user;
    sulfur_x3d_runtime *runtime = access->runtime;
    const x3d_script *script = runtime->nodes[access->script].script;
    const double time = x3d_script_timestamp(script);
    if (!script_text(&arguments[0])) return SULFUR_STATUS_INVALID_ARGUMENT;
    const char *operation = arguments[0].as.string.data;
    const sulfur_embed_value *args = arguments[1].as.array.items;
    const size_t length = arguments[1].as.array.count;
    if (strcmp(operation,"math") == 0) return script_math(args,length,result);
    if (strcmp(operation,"vector") == 0) return script_vector(args,length,result);
    if (strcmp(operation,"matrix") == 0) return script_matrix(args,length,result);
    if (strcmp(operation,"matrixTransform") == 0) return script_matrix_transform(args,length,result);
    if (length == 3 && token_in("getHSV setHSV",operation)) {
        double component[3];
        for (unsigned i = 0; i < 3; ++i)
            if (!script_number(&args[i],false,true,false,&component[i])) return SULFUR_STATUS_INVALID_ARGUMENT;
        const sulfur_vec3d input = {component[0],component[1],component[2]};
        sulfur_vec3d color;
        const sulfur_status status = strcmp(operation,"getHSV") == 0 ? sulfur_animation_rgb_to_hsv(input,&color) :
            sulfur_animation_hsv_to_rgb(input,&color);
        return status == SULFUR_STATUS_SUCCESS ?
            script_numbers((double[]){color.x,color.y,color.z},3,3,false,false,false,result) : status;
    }
    if (length == 0 && strcmp(operation,"time") == 0) {
        *result = (sulfur_embed_value){.kind = SULFUR_EMBED_F64,.as.f64 = time};
        return SULFUR_STATUS_SUCCESS;
    }
    if (length == 0 && strcmp(operation,"version") == 0) {
        const sulfur_embed_value version = embed_string(sulfur_version_string());
        return sulfur_embed_value_retain(&version,result);
    }
    if (length == 1 && strcmp(operation,"unsupported") == 0 && script_text(args)) {
        runtime_diagnostic(runtime,access->script,SULFUR_X3D_DIAGNOSTIC_SCRIPT_BINDING,
            args[0].as.string.data,NULL,"Browser or Scene service unavailable");
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const struct x3d_route_node *owner = &runtime->model->route_nodes[access->script];
    const sulfur_x3d_info *document = sulfur_x3d_get_info(owner->document);
    const char *source = x3d_document_node_source(owner->document,owner->document_node);
    if (length == 0 && token_in("worldURL specificationVersion",operation)) {
        const char *text = strcmp(operation,"worldURL") == 0 ? source : document->version;
        return text != NULL ? sulfur_embed_value_retain(&(sulfur_embed_value){.kind = SULFUR_EMBED_STRING,
            .as.string = {text,strlen(text)}},result) : SULFUR_STATUS_SUCCESS;
    }
    if (length == 1 && strcmp(operation,"meta") == 0 && script_text(args)) {
        for (size_t i = 0; (source == NULL || (document->source != NULL && strcmp(source,document->source) == 0)) &&
            i < document->metadata_count; ++i) {
            const sulfur_x3d_metadata *meta = sulfur_x3d_get_metadata(owner->document,i);
            if (meta->kind == SULFUR_X3D_META && strcmp(meta->name,args[0].as.string.data) == 0) {
                const sulfur_embed_value text = embed_string(meta->content);
                return sulfur_embed_value_retain(&text,result);
            }
        }
        return SULFUR_STATUS_SUCCESS;
    }
    if (length == 1 && strcmp(operation,"named") == 0 && script_text(args)) {
        for (size_t i = 0; i < access->count; ++i) {
            const struct x3d_route_node *target = &runtime->model->route_nodes[access->references[i]];
            const sulfur_x3d_node *node = sulfur_x3d_get_node(target->document,target->document_node);
            if (node != NULL && node->def != NULL && strcmp(node->def,args[0].as.string.data) == 0)
                return sulfur_embed_value_retain(&access->reference_tokens[i],result);
        }
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_x3d_script_config *config = &runtime->root->script_config;
    if (length == 1 && strcmp(operation,"print") == 0 && script_text(args)) {
        if (config->policy != NULL && config->policy->lifetime == SULFUR_EXECUTION_FINITE) {
            const size_t limit = config->policy->limits.output_bytes < (64U << 10) ?
                config->policy->limits.output_bytes : 64U << 10;
            if (access->console_bytes > limit) return SULFUR_STATUS_SUCCESS;
            if (args[0].as.string.size >= limit-access->console_bytes) {
                access->console_bytes = limit+1;
                runtime_diagnostic(runtime,access->script,SULFUR_X3D_DIAGNOSTIC_LIMIT,"Browser.print",NULL,
                    "Script console output limit reached");
                return SULFUR_STATUS_SUCCESS;
            }
            access->console_bytes += args[0].as.string.size+1;
        }
        if (config->print != NULL) config->print(time,args[0].as.string.data,config->print_user);
        return SULFUR_STATUS_SUCCESS;
    }
    if (length == 1 && strcmp(operation,"resource") == 0) {
        if (!x3d_script_available(script) || runtime->retiring_scripts || runtime->root->shutting_down_scripts ||
            !active_scope(runtime,runtime->model->route_nodes[access->script].scope)) return SULFUR_STATUS_UNSUPPORTED;
        uint64_t identity;
        if (sulfur_embed_value_to_u64(args,&identity) != SULFUR_STATUS_SUCCESS || identity == 0)
            return SULFUR_STATUS_INVALID_ARGUMENT;
        const struct x3d_route_node *node = &runtime->model->route_nodes[access->script];
        for (size_t i = 0; i < config->resource_count; ++i) {
            const sulfur_x3d_script_resource *resource = &config->resources[i];
            if (resource->identity == identity && resource->script.scope == node->scope+runtime->scope_base &&
                resource->script.source_node == node->source) {
                *result = (sulfur_embed_value){.kind = SULFUR_EMBED_BYTES,.as.bytes = {resource->data,resource->size}};
                return SULFUR_STATUS_SUCCESS;
            }
        }
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (length == 0 || runtime->retiring_scripts || runtime->root->shutting_down_scripts ||
        (!x3d_script_available(script) && !x3d_script_in_shutdown(script)) ||
        !active_scope(runtime,runtime->model->route_nodes[access->script].scope))
        return SULFUR_STATUS_UNSUPPORTED;
    if (!access->direct && !token_in("read nodeName nodeFields",operation)) {
        runtime_diagnostic(runtime,access->script,SULFUR_X3D_DIAGNOSTIC_SCRIPT_PERMISSION,operation,NULL,
            "Scene mutation requires directOutput");
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const bool routes = config->allow_routes && (config->policy == NULL ||
        sulfur_execution_policy_allows(config->policy,SULFUR_EXECUTION_SUBSYSTEM,"x3d.routes",0));
    if (length == 1 && routes && strcmp(operation,"unroute") == 0) {
        uint64_t connection;
        if (sulfur_embed_value_to_u64(args,&connection) != SULFUR_STATUS_SUCCESS || connection == 0)
            return SULFUR_STATUS_INVALID_ARGUMENT;
        for (size_t i = 0; i < X3D_SCRIPT_ROUTES; ++i) {
            if (access->routes[i] == connection) {
                access->routes[i] = 0;
                return sulfur_event_disconnect(runtime->events,connection);
            }
        }
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const bool create = length == 2 && config->allow_hierarchy && strcmp(operation,"create") == 0;
    const uint64_t id = script_token_id(access,&args[create ? 1 : 0]);
    if (id == 0) return SULFUR_STATUS_UNSUPPORTED;
    if (id > UINT64_MAX-X3D_SCRIPT_CREATED) {
        const size_t slot = (size_t)(UINT64_MAX-id);
        if (length != 1 || !config->allow_hierarchy || strcmp(operation,"remove") != 0 ||
            access->created[slot] == UINT32_MAX) return SULFUR_STATUS_UNSUPPORTED;
        return script_remove_node(access,slot);
    }
    if (id > access->count) return SULFUR_STATUS_UNSUPPORTED;
    const uint32_t index = access->references[id-1];
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    if (node->definition != UINT32_MAX && sulfur_scene_get_definition(asset->native_scene,node->definition) == NULL)
        return SULFUR_STATUS_UNSUPPORTED;
    if (length == 1 && strcmp(operation,"nodeName") == 0)
        return sulfur_embed_value_retain(&(sulfur_embed_value){.kind = SULFUR_EMBED_STRING,
            .as.string = {node->node_type,strlen(node->node_type)}},result);
    if (length == 1 && strcmp(operation,"nodeFields") == 0) {
        size_t count;
        const sulfur_x3d_field_definition *fields = sulfur_x3d_get_field_definitions(node->node_type,&count);
        sulfur_embed_value entries[128][3], rows[128];
        if (count > sizeof(rows)/sizeof(*rows)) return SULFUR_STATUS_INVALID_RANGE;
        size_t used = 0;
        for (size_t i = 0; i < count; ++i) {
            const sulfur_x3d_field_definition *field = &fields[i];
            if (sulfur_x3d_find_field_definition(node->node_type,field->name,node->major) == NULL) continue;
            entries[used][0] = embed_string(field->name);
            entries[used][1] = (sulfur_embed_value){.kind = SULFUR_EMBED_I64,.as.i64 = X3D_ACCESS_CONSTANT+field->access};
            entries[used][2] = (sulfur_embed_value){.kind = SULFUR_EMBED_I64,.as.i64 = field->type};
            rows[used] = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,.as.array = {entries[used],3}};
            ++used;
        }
        return sulfur_embed_value_retain(&(sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,.as.array = {rows,used}},result);
    }
    if (create && grouping_node(node->node_type)) return script_create_node(access,&args[0],node->definition,result);
    if (length == 4 && routes && strcmp(operation,"route") == 0)
        return script_connect(access,args,index,result);
    if (length < 2 || !script_text(&args[1])) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (length == 2 && strcmp(operation,"read") == 0) {
        const char *name = args[1].as.string.data;
        const sulfur_x3d_field_definition *field = sulfur_x3d_find_field_definition(node->node_type,name,node->major);
        if (field == NULL || field->access == SULFUR_X3D_INPUT_ONLY) return SULFUR_STATUS_UNSUPPORTED;
        sulfur_embed_value values[] = {embed_string(x3d_field_type_name(field->type)),{0}};
        sulfur_status status = script_read_field(runtime,index,name,&values[1]);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_embed_value_retain(&(sulfur_embed_value){
                .kind = SULFUR_EMBED_ARRAY,.as.array = {values,2}},result);
        sulfur_embed_value_release(&values[1]);
        return status;
    }
    if (length == 3 && strcmp(operation,"write") == 0) {
        const uint32_t field = runtime_route_field(runtime,node,args[1].as.string.data,false);
        if (field != UINT32_MAX) return script_send_value(runtime,field,&args[2],access,time,false);
    }
    return SULFUR_STATUS_UNSUPPORTED;
}

static const x3d_script_source *runtime_script_source(const sulfur_x3d_runtime *runtime,uint32_t index)
{
    const struct x3d_runtime_node *state = &runtime->nodes[index];
    return state->script_replaced ? state->script_override : runtime->model->route_nodes[index].script_source;
}

static sulfur_status start_script(sulfur_x3d_runtime *runtime,uint32_t index,double time)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    const sulfur_x3d_document *document = node->script_document;
    const sulfur_x3d_node *source = sulfur_x3d_get_node(document,node->document_node);
    size_t count;
    const sulfur_x3d_field_definition *fields = sulfur_x3d_get_script_fields(document,node->document_node,&count);
    enum { MAX_SCRIPT_FIELDS = 128 };
    if (count > MAX_SCRIPT_FIELDS) return SULFUR_STATUS_INVALID_RANGE;
    sulfur_embed_value values[MAX_SCRIPT_FIELDS+2][4] = {0};
    sulfur_embed_value rows[MAX_SCRIPT_FIELDS+2];
    struct x3d_script_access *access = calloc(1,sizeof(*access));
    if (access == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    access->runtime = runtime;
    access->script = index;
    const sulfur_x3d_field *direct = sulfur_x3d_find_field(document,node->document_node,"directOutput");
    access->direct = direct != NULL && direct->value.boolean;
    for (size_t i = 0; i < X3D_SCRIPT_CREATED; ++i) access->created[i] = UINT32_MAX;
    uint32_t references[MAX_SCRIPT_FIELDS][X3D_SCRIPT_REFERENCES];
    uint8_t reference_count[MAX_SCRIPT_FIELDS] = {0};
    sulfur_x3d_script_config local = runtime->root->script_config;
    sulfur_execution_policy policy;
    sulfur_execution_policy_default(SULFUR_EXECUTION_X3D,&policy);
    const sulfur_execution_policy *host = local.policy;
    if (host != NULL) {
        policy = *host;
    } else if (local.request_timeout_ns != 0) {
        policy.session.request_wall_ns = local.request_timeout_ns;
        policy.session.startup_wall_ns = local.request_timeout_ns;
    }
    sulfur_execution_grant grants[1+X3D_SCRIPT_REFERENCES+X3D_SCRIPT_CREATED];
    size_t grant_count = 0;
    const bool allow_broker = host == NULL ||
        sulfur_execution_policy_allows(host,SULFUR_EXECUTION_BINDING,"__sulfur_sai",0);
    if (allow_broker) grants[grant_count++] = (sulfur_execution_grant){
        .access = SULFUR_EXECUTION_BINDING,.name = "__sulfur_sai"};
    if (allow_broker) {
        for (size_t i = 0; i < count; ++i) {
            const sulfur_x3d_field_definition *field = &fields[i];
            if ((field->type != SULFUR_X3D_SFNODE && field->type != SULFUR_X3D_MFNODE) ||
                (field->access != SULFUR_X3D_INITIALIZE_ONLY && field->access != SULFUR_X3D_INPUT_OUTPUT)) continue;
            const sulfur_x3d_node *decl = script_field_declaration(document,source,field->name);
            for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document,decl != NULL ? decl->first_child : UINT32_MAX);
                child != NULL && reference_count[i] < X3D_SCRIPT_REFERENCES;
                child = sulfur_x3d_get_node(document,child->next_sibling)) {
                const sulfur_x3d_node *target = script_reference(document,source,child);
                if (target == NULL) continue;
                for (uint32_t n = 0; n < runtime->model->node_count; ++n) {
                    const struct x3d_route_node *candidate = &runtime->model->route_nodes[n];
                    if (candidate->scope != node->scope || candidate->document_node != target->id ||
                        (candidate->definition == UINT32_MAX && candidate->interpolator == UINT32_MAX)) continue;
                    const uint64_t id = ((uint64_t)(candidate->scope+runtime->scope_base)<<32U) | (candidate->source+1U);
                    if (host != NULL && !sulfur_execution_policy_allows(host,SULFUR_EXECUTION_SCENE,NULL,id)) break;
                    size_t slot = 0;
                    while (slot < access->count && access->references[slot] != n) ++slot;
                    if (slot == X3D_SCRIPT_REFERENCES) break;
                    if (slot == access->count) {
                        access->references[access->count++] = n;
                        grants[grant_count++] = (sulfur_execution_grant){.access = SULFUR_EXECUTION_SCENE,.identity = slot+1};
                    }
                    references[i][reference_count[i]++] = (uint32_t)slot+1;
                    break;
                }
                if (field->type == SULFUR_X3D_SFNODE) break;
            }
        }
        if (access->direct && local.allow_hierarchy && (host == NULL ||
            sulfur_execution_policy_allows(host,SULFUR_EXECUTION_SUBSYSTEM,"x3d.hierarchy",0))) {
            for (size_t i = 0; i < X3D_SCRIPT_CREATED; ++i)
                grants[grant_count++] = (sulfur_execution_grant){.access = SULFUR_EXECUTION_SCENE,.identity = UINT64_MAX-i};
        }
    }
    policy.grants = grants;
    policy.grant_count = grant_count;
    local.policy = &policy;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const sulfur_embed_binding binding = {.name = "__sulfur_sai",.kind = SULFUR_EMBED_BIND_FUNCTION,
        .as.function = {script_access_call,access}};
    if (allow_broker) {
        const sulfur_embed_value_kind args[] = {SULFUR_EMBED_STRING,SULFUR_EMBED_ARRAY};
        status = sulfur_embed_sandbox_broker_create(&policy,&access->broker);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_embed_sandbox_broker_add(access->broker,&binding,args,2,SULFUR_EMBED_SANDBOX_ANY_VALUE);
    }
    for (size_t i = 0; i < access->count && status == SULFUR_STATUS_SUCCESS; ++i)
        status = script_token(access,i+1,&access->reference_tokens[i]);
    sulfur_embed_value node_values[MAX_SCRIPT_FIELDS][X3D_SCRIPT_REFERENCES];
    size_t used = 0;
    for (; used < count && status == SULFUR_STATUS_SUCCESS; ++used) {
        const sulfur_x3d_field_definition *field = &fields[used];
        values[used][0] = embed_string(field->name);
        values[used][1] = (sulfur_embed_value){.kind = SULFUR_EMBED_I64,.as.i64 = field->access};
        rows[used] = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,.as.array = {values[used],4}};
        const bool single_node = field->type == SULFUR_X3D_SFNODE;
        const bool multi_node = field->type == SULFUR_X3D_MFNODE;
        values[used][3] = embed_string(x3d_field_type_name(field->type));
        if (single_node || multi_node) {
            for (size_t n = 0; n < reference_count[used]; ++n)
                node_values[used][n] = access->reference_tokens[references[used][n]-1];
            if (multi_node || reference_count[used] != 0) {
                const sulfur_embed_value base = single_node ? node_values[used][0] :
                    (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,.as.array = {node_values[used],reference_count[used]}};
                status = sulfur_embed_value_retain(&base,&values[used][2]);
            }
            continue;
        }
        const sulfur_x3d_field *initial = sulfur_x3d_find_field(document,node->document_node,field->name);
        if (initial == NULL && field->access != SULFUR_X3D_INPUT_ONLY && field->access != SULFUR_X3D_OUTPUT_ONLY) {
            const sulfur_x3d_node *decl = script_field_declaration(document,source,field->name);
            if (decl != NULL) initial = sulfur_x3d_find_field(document,decl->id,"value");
        }
        status = script_default(field,initial != NULL ? initial->raw : NULL,&values[used][2]);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const struct x3d_runtime_node *state = &runtime->nodes[index];
        const sulfur_x3d_field *authored_urls = sulfur_x3d_find_field(document,node->document_node,"url");
        sulfur_embed_value urls[128];
        const size_t url_count = state->script_replaced ? state->script_url_count :
            authored_urls != NULL ? authored_urls->count : 0;
        if (url_count > sizeof(urls)/sizeof(*urls)) status = SULFUR_STATUS_INVALID_RANGE;
        const char *cursor = state->script_urls;
        for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < url_count; ++i) {
            urls[i] = embed_string(state->script_replaced ? cursor : authored_urls->value.strings[i]);
            if (state->script_replaced) cursor += urls[i].as.string.size+1;
        }
        values[count][0] = embed_string("url");
        values[count][1] = (sulfur_embed_value){.kind = SULFUR_EMBED_I64,.as.i64 = SULFUR_X3D_INPUT_OUTPUT};
        values[count][2] = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,.as.array = {urls,url_count}};
        values[count][3] = embed_string("MFString");
        rows[count] = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,.as.array = {values[count],4}};
        if (node->major >= 4) {
            values[count+1][0] = embed_string("load");
            values[count+1][1] = (sulfur_embed_value){.kind = SULFUR_EMBED_I64,.as.i64 = SULFUR_X3D_INPUT_OUTPUT};
            values[count+1][2] = (sulfur_embed_value){.kind = SULFUR_EMBED_BOOL,.as.boolean = state->script_loading_enabled};
            values[count+1][3] = embed_string("SFBool");
            rows[count+1] = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,.as.array = {values[count+1],4}};
        }
        sulfur_embed_value names[SULFUR_X3D_MFIMAGE+5][2], constants[SULFUR_X3D_MFIMAGE+5];
        const char *const access_names[] = {"initializeOnly","inputOnly","outputOnly","inputOutput"};
        for (unsigned i = 0; i < sizeof(constants)/sizeof(*constants); ++i) {
            const char *name = i < SULFUR_X3D_MFIMAGE ? x3d_field_type_name((sulfur_x3d_field_type)(i+1)) :
                i == SULFUR_X3D_MFIMAGE ? "X3DNode" : access_names[i-SULFUR_X3D_MFIMAGE-1];
            const unsigned number = i < SULFUR_X3D_MFIMAGE ? i+1 :
                i == SULFUR_X3D_MFIMAGE ? X3D_NODE_CONSTANT : X3D_ACCESS_CONSTANT+i-SULFUR_X3D_MFIMAGE-1;
            names[i][0] = embed_string(name);
            names[i][1] = (sulfur_embed_value){.kind = SULFUR_EMBED_I64,.as.i64 = number};
            constants[i] = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,.as.array = {names[i],2}};
        }
        const sulfur_embed_value environment[] = {
            {.kind = SULFUR_EMBED_ARRAY,.as.array = {rows,count+1+(node->major >= 4)}},
            {.kind = SULFUR_EMBED_ARRAY,.as.array = {constants,sizeof(constants)/sizeof(*constants)}},
        };
        const sulfur_embed_value data = {.kind = SULFUR_EMBED_ARRAY,.as.array = {environment,2}};
        if (status == SULFUR_STATUS_SUCCESS)
            status = x3d_script_create(&local,runtime_script_source(runtime,index),
                x3d_document_node_source(document,node->document_node),runtime->root->allow_script,runtime->root->script_permission_user,
                &data,allow_broker ? &binding : NULL,access->broker,runtime->events,index,time,&runtime->nodes[index].script);
    }
    for (size_t i = 0; i < used; ++i) sulfur_embed_value_release(&values[i][2]);
    if (status == SULFUR_STATUS_SUCCESS) runtime->nodes[index].script_access = access;
    else {
        for (size_t i = 0; i < access->count; ++i) sulfur_embed_value_release(&access->reference_tokens[i]);
        sulfur_embed_sandbox_broker_destroy(access->broker);
        free(access);
    }
    return status;
}

static void receive_time_output(const sulfur_time_sensor_event *event,void *user)
{
    sulfur_x3d_runtime *runtime = user;
    if (runtime->error != SULFUR_STATUS_SUCCESS || event->sensor >= runtime->sensor_count) return;
    const uint32_t node = runtime->timer_nodes[event->sensor];
    if (node != UINT32_MAX) {
        static const char *const fields[] = {"fraction_changed","time","cycleTime","elapsedTime","isActive","isPaused"};
        const double value = event->output == SULFUR_TIME_FRACTION ? event->value.fraction :
            event->output >= SULFUR_TIME_IS_ACTIVE ? event->value.boolean : event->value.seconds;
        runtime->error = emit_route_field(runtime,node,fields[event->output],event->timestamp,
            &(const struct x3d_event_value){.count = 1,.scalar = {value}});
    }
    for (uint32_t i = 0; i < runtime->inline_count && runtime->error == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted == NULL) continue;
        mounted->error = SULFUR_STATUS_SUCCESS;
        receive_time_output(event,mounted);
        runtime->error = mounted->error;
    }
}

static sulfur_status apply_time_input(sulfur_x3d_runtime *runtime,uint32_t node,const char *name,
    double value,bool *accepted)
{
    static const char *const fields[] = {"cycleInterval","startTime","stopTime","pauseTime","resumeTime","enabled","loop"};
    for (unsigned i = 0; i < sizeof(fields)/sizeof(*fields); ++i) {
        if (strcmp(name,fields[i]) == 0) {
            const sulfur_time_sensor_value input = i >= SULFUR_TIME_ENABLED ?
                (sulfur_time_sensor_value){.boolean = value != 0} : (sulfur_time_sensor_value){.seconds = value};
            const sulfur_status status = sulfur_time_sensor_set(runtime->instance,runtime->nodes[node].sensor,
                (sulfur_time_sensor_input)i,input,receive_time_output,runtime,accepted);
            return status == SULFUR_STATUS_SUCCESS ? runtime->error : status;
        }
    }
    return SULFUR_STATUS_UNSUPPORTED;
}

static sulfur_scene_audio_emitter sound_emitter(const sulfur_x3d_runtime *runtime,
    const struct x3d_runtime_voice *voice)
{
    sulfur_scene_audio_emitter emitter = sulfur_scene_audio_emitter_default();
    if (voice->source == UINT32_MAX) {
        emitter.spatialize = false;
        emitter.profile.distance_model = SULFUR_AUDIO_DISTANCE_NONE;
    } else {
        const struct x3d_sound *source = &runtime->sounds[voice->source];
        emitter = source->emitter;
        emitter.gain *= source->enabled ? source->intensity : 0.f;
    }
    const float clip_gain = voice->clip == UINT32_MAX ? 1.f : runtime->clips[voice->clip].gain;
    double gain = (double)emitter.gain * clip_gain;
    if (voice->destination != UINT32_MAX) {
        const struct x3d_sound *destination = &runtime->sounds[voice->destination];
        gain *= destination->enabled ? destination->emitter.gain : 0.f;
    }
    emitter.gain = (float)fmin(gain,FLT_MAX);
    return emitter;
}

static const char *destination_mismatch(const struct x3d_runtime_audio *audio,const struct x3d_sound *destination,
    const sulfur_audio_layout *layout)
{
    const char *device = audio->config.destination_device_id;
    if (*destination->device != 0 && (device == NULL || strcmp(device,destination->device) != 0))
        return "mediaDeviceID";
    if ((destination->channel_mode == SULFUR_AUDIO_CHANNELS_EXPLICIT && layout->speaker_count != destination->max_channels) ||
        (destination->channel_mode == SULFUR_AUDIO_CHANNELS_CLAMPED_MAX && layout->speaker_count > destination->max_channels))
        return "maxChannelCount";
    return NULL;
}

static sulfur_status emit_destination_state(sulfur_x3d_runtime *runtime,uint32_t node,const struct x3d_sound *destination,
    double time,bool channels)
{
    const struct x3d_runtime_audio *audio = runtime->root->audio;
    sulfur_audio_layout layout;
    sulfur_status status = sulfur_audio_renderer_get_layout(audio->config.renderer,&layout);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const bool available = destination_mismatch(audio,destination,&layout) == NULL;
    if (channels) status = emit_route_field(runtime,node,"channelCount",time,
        &(const struct x3d_event_value){.count = 1,.scalar = {available ? layout.speaker_count : 0}});
    if (status == SULFUR_STATUS_SUCCESS) status = emit_route_field(runtime,node,"isActive",time,
        &(const struct x3d_event_value){.count = 1,.scalar = {available && destination->enabled}});
    return status;
}

static uint32_t runtime_sound(const sulfur_x3d_runtime *runtime,uint32_t definition)
{
    for (uint32_t i = 0; i < runtime->model->sound_count; ++i) {
        if (runtime->sounds[i].definition+runtime->mapping.definition == definition) return i;
    }
    return UINT32_MAX;
}

static uint32_t runtime_clip(const sulfur_x3d_runtime *runtime,uint32_t definition)
{
    for (uint32_t i = 0; i < runtime->model->audio_clip_count; ++i) {
        if (runtime->model->audio_clips[i].definition+runtime->mapping.definition == definition) return i;
    }
    return UINT32_MAX;
}

static uint64_t audio_frame(const struct x3d_runtime_audio *audio,double time)
{
    const double frames = (time-audio->config.time_origin)*audio->config.sample_rate;
    return frames > 0 ? (uint64_t)frames : 0;
}

static const struct x3d_audio_clip *runtime_audio_clip(const sulfur_x3d_runtime *runtime,uint32_t clip)
{
    return runtime->clips[clip].replaced ? &runtime->clips[clip].replacement : &runtime->model->audio_clips[clip];
}

static void release_voices(sulfur_x3d_runtime *runtime);

static sulfur_status refresh_audio_input(sulfur_x3d_runtime *runtime,struct x3d_runtime_voice *voice,double timestamp)
{
    const struct x3d_audio_clip *definition = &runtime->model->audio_clips[voice->clip];
    const struct x3d_runtime_clip *playback = &runtime->clips[voice->clip];
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (voice->oscillator != NULL) {
        status = sulfur_audio_node_set_param(voice->oscillator,SULFUR_AUDIO_PARAM_FREQUENCY,playback->frequency);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_audio_node_set_param(voice->oscillator,SULFUR_AUDIO_PARAM_DETUNE,playback->detune);
    } else if (definition->kind <= AUDIO_BUFFER) {
        const float pitch = definition->kind == AUDIO_BUFFER ?
            playback->pitch * exp2f(playback->detune / 1200.f) : playback->pitch;
        if (definition->kind == AUDIO_BUFFER)
            status = sulfur_audio_sound_set_playback_rate(voice->sound,pitch);
        else status = sulfur_audio_sound_ramp(voice->sound,SULFUR_AUDIO_SOUND_PITCH,pitch,
            audio_frame(runtime->root->audio,timestamp),0);
        if (status == SULFUR_STATUS_RESOURCE_BUSY) status = sulfur_audio_sound_set_pitch(voice->sound,pitch);
        if (status == SULFUR_STATUS_SUCCESS && voice->decoder == NULL)
            status = sulfur_audio_sound_set_looping(voice->sound,playback->loop);
    }
    return status;
}

static sulfur_status refresh_sound_voices(sulfur_x3d_runtime *runtime,uint32_t sound,uint32_t clip,double timestamp)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < runtime->voice_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        struct x3d_runtime_voice *voice = &runtime->voices[i];
        if (sound != UINT32_MAX && voice->source != sound && voice->destination != sound) continue;
        if (voice->element != NULL && (clip == UINT32_MAX || voice->clip == clip)) {
            const sulfur_scene_audio_emitter emitter = sound_emitter(runtime,voice);
            status = sulfur_scene_audio_set_emitter(runtime->root->audio->bridge,voice->element,&emitter);
            if (status == SULFUR_STATUS_SUCCESS && clip != UINT32_MAX)
                status = refresh_audio_input(runtime,voice,timestamp);
        }
        if (clip == UINT32_MAX || voice->processing == NULL) continue;
        for (uint32_t j = 0; j < voice->processing->count && status == SULFUR_STATUS_SUCCESS; ++j) {
            struct x3d_runtime_voice *input = voice->processing->nodes[j].source;
            if (input == NULL || input->sound == NULL || input->clip != clip) continue;
            status = refresh_audio_input(runtime,input,timestamp);
            if (status == SULFUR_STATUS_SUCCESS)
                status = sulfur_audio_sound_set_gain(input->sound,runtime->clips[clip].gain);
        }
    }
    return status;
}

static sulfur_status update_audio_clip(sulfur_x3d_runtime *runtime,uint32_t node,const char *name,const double *values,
    double timestamp,bool *accepted)
{
    const uint32_t clip = runtime_clip(runtime,runtime->model->route_nodes[node].definition);
    if (clip == UINT32_MAX) return SULFUR_STATUS_UNSUPPORTED;
    struct x3d_runtime_clip *playback = &runtime->clips[clip];
    const struct x3d_audio_clip *definition = runtime_audio_clip(runtime,clip);
    const double value = values[0];
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    *accepted = isfinite(value);
    if (!*accepted) return status;
    if (token_in("pitch speed playbackRate detune",name) && definition->kind <= AUDIO_BUFFER) {
        const float rate = strcmp(name,"detune") == 0 ? playback->pitch : (float)value;
        const float detune = strcmp(name,"detune") == 0 ? (float)value : playback->detune;
        const double pitch = rate * exp2((definition->kind == AUDIO_BUFFER ? detune : 0.f) / 1200.0);
        *accepted = fabs(pitch) <= SULFUR_AUDIO_MAX_PITCH && (definition->kind == AUDIO_BUFFER || pitch > 0);
        if (!*accepted) return status;
        playback->pitch = rate;
        playback->detune = detune;
        if (definition->duration > 0) {
            bool interval_accepted;
            if (pitch != 0)
                status = apply_time_input(runtime,node,"cycleInterval",definition->duration/fabs(pitch),&interval_accepted);
            if (status == SULFUR_STATUS_SUCCESS && definition->kind == AUDIO_BUFFER)
                status = apply_time_input(runtime,node,"loop",playback->loop || pitch == 0,&interval_accepted);
        }
    } else if (strcmp(name,"gain") == 0) {
        *accepted = value >= 0 && value <= FLT_MAX;
        if (*accepted) playback->gain = (float)value;
    } else if (strcmp(name,"frequency") == 0 || strcmp(name,"detune") == 0) {
        const bool frequency = strcmp(name,"frequency") == 0;
        *accepted = fabs(value) <= FLT_MAX && (!frequency || value >= 0);
        if (*accepted) {
            if (frequency) playback->frequency = (float)value;
            else playback->detune = (float)value;
        }
    } else if (strcmp(name,"position") == 0) {
        *accepted = isfinite(values[1]) && isfinite(values[2]);
        if (*accepted) playback->position = (sulfur_vec3d){values[0],values[1],values[2]};
    } else if (strcmp(name,"orientation") == 0) {
        sulfur_quatd orientation = sulfur_quatd_identity();
        *accepted = values[3] == 0 || sulfur_quatd_from_axis_angle((sulfur_vec3d){values[0],values[1],values[2]},
            values[3],&orientation) == SULFUR_STATUS_SUCCESS;
        if (*accepted) playback->orientation = orientation;
    } else if (strcmp(name,"trackCurrentView") == 0) {
        playback->track_view = value != 0;
    } else if (strcmp(name,"dopplerEnabled") == 0) {
        playback->doppler = value != 0;
    } else {
        const bool loop = strcmp(name,"loop") == 0;
        status = apply_time_input(runtime,node,name,loop && definition->kind == AUDIO_BUFFER && playback->pitch == 0.f ?
            1 : value,accepted);
        if (status == SULFUR_STATUS_SUCCESS && loop) playback->loop = value != 0;
    }
    if (*accepted && status == SULFUR_STATUS_SUCCESS && runtime->root->audio != NULL)
        status = refresh_sound_voices(runtime,UINT32_MAX,clip,timestamp);
    return status;
}

static sulfur_status update_acoustic_properties(sulfur_x3d_runtime *runtime,uint32_t node,const char *field,
    double value,bool *accepted)
{
    struct x3d_runtime_node *state = &runtime->nodes[node];
    const struct x3d_route_node *route = &runtime->model->route_nodes[node];
    float coefficients[4];
    bool enabled = state->acoustic_edited ? state->acoustic_enabled : route->binding->acoustic_enabled;
    memcpy(coefficients,state->acoustic_edited ? state->acoustic_coefficients : route->binding->acoustic_coefficients,
        sizeof(coefficients));
    if (strcmp(field,"enabled") == 0) enabled = value != 0;
    else {
        const char *const names[] = {"absorption","diffuse","refraction","specular"};
        for (size_t i = 0; i < sizeof(names)/sizeof(*names); ++i) {
            if (strcmp(names[i],field) == 0) coefficients[i] = (float)value;
        }
    }
    sulfur_audio_acoustic_material material;
    *accepted = sulfur_audio_acoustic_material_from_coefficients(coefficients[0],coefficients[1],
        coefficients[2],coefficients[3],&material) == SULFUR_STATUS_SUCCESS;
    if (*accepted) {
        memcpy(state->acoustic_coefficients,coefficients,sizeof(coefficients));
        state->acoustic_enabled = enabled;
        state->acoustic_edited = true;
        if (runtime->root->audio != NULL) runtime->root->audio->acoustics_prepared = false;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status update_audio_processor(sulfur_x3d_runtime *runtime,uint32_t node,const char *name,
    const struct x3d_event_value *payload,double timestamp,bool *accepted)
{
    const uint32_t group = runtime_sound(runtime,runtime->model->route_nodes[node].definition);
    if (group == UINT32_MAX) return SULFUR_STATUS_UNSUPPORTED;
    struct x3d_sound *sound = &runtime->sounds[group];
    struct x3d_audio_processor next = sound->processor;
    const double value = payload->scalar[0];
    const char *text = payload->text != NULL ? payload->text : "";
    sulfur_audio_param parameter = 0;
    bool enabled = sound->enabled;
    *accepted = true;
    if (strcmp(name,"enabled") == 0) {
        enabled = value != 0;
        if (audio_processor_timed(next.kind) && runtime->nodes[node].sensor != UINT32_MAX) {
            const sulfur_status status = apply_time_input(runtime,node,name,value,accepted);
            if (status != SULFUR_STATUS_SUCCESS || !*accepted) return status;
        }
    } else if (token_in("startTime stopTime pauseTime resumeTime",name)) {
        if (runtime->nodes[node].sensor == UINT32_MAX) return SULFUR_STATUS_UNSUPPORTED;
        return apply_time_input(runtime,node,name,value,accepted);
    } else if (strcmp(name,"channelSelection") == 0) {
        *accepted = value >= 0 && value < SULFUR_AUDIO_MAX_CHANNELS;
        if (*accepted) next.selected_channel = (uint32_t)value;
    } else if (strcmp(name,"channelCountMode") == 0) {
        next.channels.mode = audio_channel_count_mode(text);
        *accepted = next.channels.mode != 0;
    } else if (strcmp(name,"channelInterpretation") == 0) {
        next.channels.interpretation = audio_channel_interpretation(text);
        *accepted = next.channels.interpretation != 0;
    } else if (strcmp(name,"oversample") == 0) {
        *accepted = token_in("NONE 2X 4X",text);
        next.oversample = strcmp(text,"2X") == 0 ? 2 : strcmp(text,"4X") == 0 ? 4 : 1;
    } else if (strcmp(name,"type") == 0) {
        next.filter = audio_filter_type(text);
        *accepted = next.filter != 0;
    } else if (token_in("fftSize minDecibels maxDecibels smoothingTimeConstant",name)) {
        if (strcmp(name,"fftSize") == 0) next.analyser.fft_size = value >= 0 && value <= UINT32_MAX ? (uint32_t)value : 0;
        else if (strcmp(name,"minDecibels") == 0) next.analyser.min_decibels = (float)value;
        else if (strcmp(name,"maxDecibels") == 0) next.analyser.max_decibels = (float)value;
        else next.analyser.smoothing = (float)value;
        *accepted = sulfur_audio_analyser_config_valid(&next.analyser);
    } else if (strcmp(name,"delayTime") == 0) {
        *accepted = value >= 0 && value <= next.max_delay;
        next.delay = value;
        parameter = SULFUR_AUDIO_PARAM_DELAY_TIME;
    } else {
        *accepted = isfinite(value) && fabs(value) <= FLT_MAX;
        if (!*accepted) return SULFUR_STATUS_SUCCESS;
        const float number = (float)value;
        if (strcmp(name,"gain") == 0) {
            next.gain = number;
            if (next.kind == SULFUR_AUDIO_NODE_BIQUAD) parameter = SULFUR_AUDIO_PARAM_GAIN;
        } else if (strcmp(name,"frequency") == 0 && number >= 0) {
            next.frequency = number;
            parameter = SULFUR_AUDIO_PARAM_FREQUENCY;
        } else if (strcmp(name,"qualityFactor") == 0 && number >= 0) {
            next.quality = number;
            parameter = SULFUR_AUDIO_PARAM_Q;
        } else if (strcmp(name,"detune") == 0) {
            next.detune = number;
            parameter = SULFUR_AUDIO_PARAM_DETUNE;
        } else {
            for (size_t i = 0; i < sizeof(compressor_parameters)/sizeof(*compressor_parameters); ++i) {
                if (strcmp(name,compressor_fields[i]) == 0) {
                    next.dynamics[i] = number;
                    parameter = compressor_parameters[i];
                    break;
                }
            }
            *accepted = parameter != 0;
        }
    }
    if (!*accepted) return SULFUR_STATUS_SUCCESS;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < runtime->voice_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        struct x3d_runtime_graph *graph = runtime->voices[i].processing;
        if (graph == NULL) continue;
        for (uint32_t j = 0; j < graph->count && status == SULFUR_STATUS_SUCCESS; ++j) {
            struct x3d_graph_node *entry = &graph->nodes[j];
            if (entry->group != group) continue;
            if (parameter != 0) {
                const uint64_t frame = audio_frame(runtime->root->audio,timestamp);
                status = sulfur_audio_node_set_param_at(entry->node,parameter,(float)value,frame);
            } else if (token_in("fftSize minDecibels maxDecibels smoothingTimeConstant",name)) {
                status = sulfur_audio_node_set_analyser(entry->node,&next.analyser);
            } else if (strcmp(name,"oversample") == 0) {
                if (next.oversample != sound->processor.oversample)
                    status = sulfur_audio_node_set_waveshaper_oversample(entry->node,next.oversample);
            } else if (strcmp(name,"type") == 0) {
                status = sulfur_audio_node_set_biquad(entry->node,next.filter);
            } else if (strcmp(name,"channelSelection") == 0 && next.selected_channel < graph->channel_capacity) {
                status = sulfur_audio_node_select_channel(entry->node,next.selected_channel);
            } else if (token_in("channelCountMode channelInterpretation",name)) {
                sulfur_audio_channel_config config = next.channels;
                if (next.kind == SULFUR_AUDIO_NODE_CHANNEL_MERGER) {
                    config.channel_count = 1;
                    config.mode = SULFUR_AUDIO_CHANNELS_EXPLICIT;
                }
                if ((next.kind == SULFUR_AUDIO_NODE_CONVOLVER || next.kind == SULFUR_AUDIO_NODE_COMPRESSOR) &&
                    config.mode == SULFUR_AUDIO_CHANNELS_MAX) config.mode = SULFUR_AUDIO_CHANNELS_CLAMPED_MAX;
                status = sulfur_audio_node_set_channel_config(entry->input,&config);
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sound->processor = next;
        sound->enabled = enabled;
    }
    return status;
}

static sulfur_status update_sound(sulfur_x3d_runtime *runtime,uint32_t node,const char *name,const double *values,
    double timestamp,bool *accepted)
{
    const uint32_t index = runtime_sound(runtime,runtime->model->route_nodes[node].definition);
    if (index == UINT32_MAX) return SULFUR_STATUS_UNSUPPORTED;
    struct x3d_sound *sound = &runtime->sounds[index];
    sulfur_scene_audio_emitter emitter = sound->emitter;
    const sulfur_vec3d vector = {values[0],values[1],values[2]};
    if (strcmp(name,"location") == 0) emitter.location = vector;
    else if (strcmp(name,"direction") == 0) emitter.direction = vector;
    else if (strcmp(name,"gain") == 0) emitter.gain = (float)values[0];
    else if (strcmp(name,"referenceDistance") == 0) emitter.min_front = emitter.min_back = values[0];
    else if (strcmp(name,"maxDistance") == 0) emitter.max_front = emitter.max_back = values[0];
    else if (strcmp(name,"coneInnerAngle") == 0) emitter.profile.cone_inner_angle = values[0];
    else if (strcmp(name,"coneOuterAngle") == 0) emitter.profile.cone_outer_angle = values[0];
    else if (strcmp(name,"coneOuterGain") == 0) emitter.profile.cone_outer_gain = (float)values[0];
    else if (strcmp(name,"rolloffFactor") == 0) emitter.profile.rolloff = values[0];
    else if (strcmp(name,"minFront") == 0) emitter.min_front = values[0];
    else if (strcmp(name,"minBack") == 0) emitter.min_back = values[0];
    else if (strcmp(name,"maxFront") == 0) emitter.max_front = values[0];
    else if (strcmp(name,"maxBack") == 0) emitter.max_back = values[0];
    const bool enabled = strcmp(name,"enabled") == 0 ? values[0] != 0 : sound->enabled;
    const float intensity = strcmp(name,"intensity") == 0 ? (float)values[0] : sound->intensity;
    const float priority = strcmp(name,"priority") == 0 ? (float)values[0] : sound->priority;
    *accepted = priority >= 0 && priority <= 1 && isfinite(emitter.location.x) && isfinite(emitter.location.y) && isfinite(emitter.location.z) &&
        isfinite(emitter.direction.x) && isfinite(emitter.direction.y) && isfinite(emitter.direction.z) &&
        sulfur_vec3d_length_sq(emitter.direction) > 0 && isfinite(emitter.gain) && emitter.gain >= 0 &&
        intensity >= 0 && intensity <= 1 && sulfur_audio_spatial_profile_valid(&emitter.profile) &&
        emitter.min_front >= 0 && emitter.min_back >= 0 && emitter.max_front >= emitter.min_front &&
        emitter.max_back >= emitter.min_back && isfinite(emitter.max_front) && isfinite(emitter.max_back);
    if (!*accepted) return SULFUR_STATUS_SUCCESS;
    const bool enabled_changed = sound->enabled != enabled;
    sound->emitter = emitter;
    sound->enabled = enabled;
    sound->intensity = intensity;
    sound->priority = priority;
    if (strcmp(name,"dopplerEnabled") == 0) sound->doppler = values[0] != 0;
    if (strcmp(name,"spatialize") == 0) sound->emitter.spatialize = values[0] != 0;
    if (runtime->root->audio == NULL) return SULFUR_STATUS_SUCCESS;
    sulfur_status status = refresh_sound_voices(runtime,index,UINT32_MAX,timestamp);
    if (status == SULFUR_STATUS_SUCCESS && sound->destination && enabled_changed)
        status = emit_destination_state(runtime,node,sound,timestamp,false);
    return status;
}

static sulfur_status announce_audio_fields(sulfur_x3d_runtime *runtime,double time)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const bool destinations = !runtime->destinations_announced && runtime->root->audio != NULL;
    for (uint32_t i = 0; (!runtime->durations_announced || destinations) &&
        i < runtime->model->node_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const struct x3d_route_node *node = &runtime->model->route_nodes[i];
        if (destinations && node->kind == ROUTE_SOUND) {
            const uint32_t group = runtime_sound(runtime,node->definition);
            if (group != UINT32_MAX && runtime->sounds[group].destination)
                status = emit_destination_state(runtime,i,&runtime->sounds[group],time,true);
        }
        if (runtime->durations_announced || node->kind != ROUTE_AUDIO_CLIP) continue;
        const uint32_t clip = runtime_clip(runtime,node->definition);
        if (clip == UINT32_MAX) continue;
        const struct x3d_audio_clip *source = runtime_audio_clip(runtime,clip);
        if (source->kind == AUDIO_CLIP)
            status = emit_route_field(runtime,i,"duration_changed",time,
                &(const struct x3d_event_value){.count = 1,.scalar = {source->duration}});
        if (source->kind == AUDIO_BUFFER) {
            sulfur_audio_buffer_view view = {0};
            if (source->resource != NULL) status = sulfur_audio_resource_get_view(source->resource,&view);
            if (status == SULFUR_STATUS_SUCCESS) status = emit_route_field(runtime,i,"bufferDuration",time,
                &(const struct x3d_event_value){.count = 1,.scalar = {fmax(0,source->duration)}});
            if (status == SULFUR_STATUS_SUCCESS) status = emit_route_field(runtime,i,"bufferLength",time,
                &(const struct x3d_event_value){.count = 1,.scalar = {view.frames}});
            if (status == SULFUR_STATUS_SUCCESS) status = emit_route_field(runtime,i,"channelCount",time,
                &(const struct x3d_event_value){.count = 1,.scalar = {view.format.channel_count}});
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) return status;
    runtime->durations_announced = true;
    runtime->destinations_announced |= destinations;
    for (uint32_t i = 0; i < runtime->inline_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) status = announce_audio_fields(mounted,time);
    }
    return status;
}

static sulfur_status interpolate_route(sulfur_x3d_runtime *runtime,uint32_t node,double timestamp,const double *value)
{
    const uint32_t index = runtime->model->route_nodes[node].interpolator;
    if (index == UINT32_MAX) return SULFUR_STATUS_UNSUPPORTED;
    const sulfur_x3d_interpolator_info *info = sulfur_x3d_get_interpolator(runtime->model,index);
    const sulfur_vec2f fraction = {(float)value[0],info->input_type == SULFUR_X3D_SFVEC2F ? (float)value[1] : 0};
    sulfur_x3d_interpolator_result result;
    sulfur_status status;
    if (runtime->interpolation != NULL) {
        status = x3d_evaluate_interpolator(runtime->model->interpolators[index],runtime->interpolation,fraction,timestamp,false);
        result = runtime->interpolation->states[index].result;
    } else {
        status = sulfur_x3d_interpolator_sample(runtime->model,runtime->instance,index,fraction,timestamp);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_x3d_interpolator_get_result(runtime->model,runtime->instance,index,&result);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS || !result.has_event) return status;
    struct x3d_event_value output = {.count = (size_t)result.count*result.components};
    double *array = NULL;
    double *values = output.scalar;
    if (output.count > 4) {
        array = malloc(output.count*sizeof(*array));
        if (array == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        output.values = values = array;
    }
    for (size_t i = 0; i < output.count; ++i) values[i] = result.values[i];
    status = emit_route_field(runtime,node,info->output_field,timestamp,&output);
    free(array);
    if (status == SULFUR_STATUS_SUCCESS && result.has_normal) {
        output = (struct x3d_event_value){.count = 3,.scalar = {result.normal.x,result.normal.y,result.normal.z}};
        status = emit_route_field(runtime,node,info->normal_field,timestamp,&output);
    }
    return status;
}

static sulfur_status update_interpolator_route(sulfur_x3d_runtime *runtime, uint32_t node,
    bool update_keys, const double *values, size_t count)
{
    const uint32_t index = runtime->model->route_nodes[node].interpolator;
    if (index == UINT32_MAX) return SULFUR_STATUS_UNSUPPORTED;
    const struct x3d_interpolator *source = runtime->model->interpolators[index];
    struct x3d_interpolation_workspace *workspace = runtime->interpolation;
    if (workspace == NULL) {
        const sulfur_status status = x3d_interpolation_workspace(runtime->model,runtime->instance,index,&workspace);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    const unsigned slot = update_keys ? 0 : 1;
    const unsigned tuple = update_keys ? 1 : source->type->components;
    if (count % tuple != 0 || count / tuple > UINT32_MAX || (update_keys && count > 65536)) return SULFUR_STATUS_INVALID_RANGE;
    if (update_keys) {
        for (size_t i = 0; i < count; ++i) {
            if (!isfinite(values[i]) || fabs(values[i]) > FLT_MAX || (i != 0 && values[i] < values[i-1]))
                return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    struct x3d_interpolator_state *state = &workspace->states[index];
    const size_t previous = (size_t)state->authored_edit_counts[slot]*tuple*sizeof(double);
    const size_t edit_bytes = count*sizeof(double);
    if (edit_bytes > X3D_INTERPOLATOR_BYTES - (workspace->authored_edit_bytes - previous))
        return SULFUR_STATUS_INVALID_RANGE;
    double *copy = count != 0 ? malloc(edit_bytes) : NULL;
    if (count != 0 && copy == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    if (copy != NULL) memcpy(copy,values,edit_bytes);
    sulfur_x3d_interpolator_values input = source->authored;
    if (update_keys || state->has_authored_edit[0]) {
        input.keys = update_keys ? copy : state->authored_edits[0];
        input.key_count = update_keys ? (uint32_t)count : state->authored_edit_counts[0];
    }
    if (!update_keys || state->has_authored_edit[1]) {
        input.values = update_keys ? state->authored_edits[1] : copy;
        input.value_count = update_keys ? state->authored_edit_counts[1] : (uint32_t)(count/tuple);
    }
    const bool compatible = source->type->array ?
        (input.key_count == 0 ? input.value_count == 0 : input.value_count % input.key_count == 0) :
        input.key_count == input.value_count;
    if (compatible) {
        const uint64_t bytes = x3d_key_bytes(source->type,&input);
        sulfur_animation_interpolator *sampler;
        const sulfur_status status = bytes > X3D_INTERPOLATOR_BYTES - workspace->override_bytes + state->override_bytes ?
            SULFUR_STATUS_INVALID_RANGE : x3d_interpolator_keys(source,&input,&sampler);
        if (status != SULFUR_STATUS_SUCCESS) {
            free(copy);
            return status;
        }
        sulfur_animation_interpolator_destroy(state->keys);
        state->keys = sampler;
        commit_interpolator_replacement(workspace,state,bytes,
            (sulfur_vec2d){input.key_count != 0 ? input.keys[0] : 0,0},
            (sulfur_vec2d){input.key_count != 0 ? input.keys[input.key_count-1] : 1,1},input.key_count);
    }
    free(state->authored_edits[slot]);
    state->authored_edits[slot] = copy;
    state->authored_edit_counts[slot] = (uint32_t)(count/tuple);
    state->has_authored_edit[slot] = true;
    workspace->authored_edit_bytes = workspace->authored_edit_bytes - previous + edit_bytes;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status apply_route_transform(sulfur_x3d_runtime *runtime,uint32_t index,sulfur_spatial_transform transform)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    struct x3d_runtime_node *state = &runtime->nodes[index];
    sulfur_mat4d local;
    sulfur_status status = sulfur_transform_spatial_f64(&transform,&local);
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_scene_placement placement = {.enabled = true,.position = {local.m[3],local.m[7],local.m[11]}};
        local.m[3] = local.m[7] = local.m[11] = 0;
        status = sulfur_scene_instance_set_definition_local_f64(runtime->instance,node->definition,local);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_instance_set_definition_placement(runtime->instance,node->definition,&placement);
        }
        if (status == SULFUR_STATUS_SUCCESS && node->kind == ROUTE_TRANSFORM) {
            status = sulfur_scene_instance_set_definition_visible(runtime->instance,node->definition,state->visible &&
                transform.scale.x != 0 && transform.scale.y != 0 && transform.scale.z != 0);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) state->transform = transform;
    return status;
}

static sulfur_status update_route_transform(sulfur_x3d_runtime *runtime,uint32_t index,const char *name,const double *value)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    struct x3d_runtime_node *state = &runtime->nodes[index];
    sulfur_spatial_transform transform = state->transform;
    if (strcmp(name,"visible") == 0) {
        const bool visible = value[0] != 0;
        const sulfur_status status = sulfur_scene_instance_set_definition_visible(runtime->instance,node->definition,
            visible && transform.scale.x != 0 && transform.scale.y != 0 && transform.scale.z != 0);
        if (status == SULFUR_STATUS_SUCCESS) {
            state->visible = visible;
        }
        return status;
    }
    const sulfur_vec3d vector = {value[0],value[1],value[2]};
    if (strcmp(name,"translation") == 0 || strcmp(name,"position") == 0) transform.translation = vector;
    else if (strcmp(name,"center") == 0) transform.center = vector;
    else if (strcmp(name,"scale") == 0) transform.scale = vector;
    else {
        sulfur_quatd *rotation = strcmp(name,"scaleOrientation") == 0 ? &transform.scale_orientation : &transform.rotation;
        if (value[3] == 0) {
            *rotation = (sulfur_quatd){0,0,0,1};
        } else {
            const sulfur_status status = sulfur_quatd_from_axis_angle(vector,value[3]*node->angle_unit,rotation);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    const sulfur_status status = apply_route_transform(runtime,index,transform);
    if (status == SULFUR_STATUS_SUCCESS && strcmp(name,"rotation") == 0) state->rotation_baseline = transform.rotation;
    return status;
}

static sulfur_status update_route_material(sulfur_x3d_runtime *runtime,uint32_t index,
    const char *name,const double *value)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    struct x3d_runtime_node *state = &runtime->nodes[index];
    const uint32_t material = node->binding->published.material;
    if (material == UINT32_MAX) return SULFUR_STATUS_SUCCESS;
    const sulfur_mesh_material *old = &state->material;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (runtime->mapped_model != NULL && !state->material_initialized) {
        if (material >= runtime->model->asset->material_count) return SULFUR_STATUS_INVALID_ARGUMENT;
        old = &runtime->model->asset->materials[material];
    } else if (runtime->mapped_model == NULL && (node->scope == 0 || !state->material_initialized)) {
        status = sulfur_scene_instance_get_shared_material(runtime->instance,material,&old);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    sulfur_mesh_material changed = *old;
    const sulfur_vec3f color = {(float)value[0],(float)value[1],(float)value[2]};
    if (strcmp(name,"diffuseColor") == 0 || strcmp(name,"baseColor") == 0) changed.diffuse = color;
    else if (strcmp(name,"emissiveColor") == 0) changed.emissive = color;
    else if (!(value[0] >= 0 && value[0] <= 1)) return SULFUR_STATUS_INVALID_ARGUMENT;
    else if (strcmp(name,"transparency") == 0) changed.opacity = (float)(1-value[0]);
    else if (strcmp(name,"metallic") == 0) changed.pbr.metallic = (float)value[0];
    else if (strcmp(name,"roughness") == 0) changed.pbr.roughness = (float)value[0];
    else {
        changed.normalized_shininess = (float)value[0];
        changed.normalized_shininess_explicit = true;
        changed.shininess = 128.f*(float)value[0];
    }
    if (runtime->mapped_model == NULL && node->scope == 0) {
        return sulfur_scene_instance_set_shared_material(runtime->instance,material,&changed);
    }
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    for (uint32_t target = 0; target < node->target_count && status == SULFUR_STATUS_SUCCESS; ++target) {
        const uint32_t definition = node->targets[target];
        for (uint32_t occurrence = sulfur_scene_next_occurrence(asset,definition,UINT32_MAX); occurrence != UINT32_MAX;
            occurrence = sulfur_scene_next_occurrence(asset,definition,occurrence)) {
            const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(runtime->instance,occurrence);
            for (uint32_t section = 0; mesh != NULL && section < mesh->geometry.section_count; ++section) {
                status = sulfur_scene_instance_set_occurrence_material(runtime->instance,occurrence,section,&changed);
                if (status != SULFUR_STATUS_SUCCESS) return status;
            }
        }
    }
    state->material = changed;
    state->material_initialized = true;
    return status;
}

static sulfur_status update_route_light(sulfur_x3d_runtime *runtime,uint32_t index,
    const char *name,const double *value)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    struct x3d_runtime_node *state = &runtime->nodes[index];
    const uint32_t light = node->binding->published.light;
    if (light == UINT32_MAX) return SULFUR_STATUS_SUCCESS;
    const sulfur_scene_light *old = &state->light;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (node->scope == 0 || !state->light_initialized) {
        status = sulfur_scene_instance_get_light(runtime->instance,runtime->mapping.light+light,&old);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    sulfur_scene_light changed = *old;
    const sulfur_vec3f vector = {(float)value[0],(float)value[1],(float)value[2]};
    if (strcmp(name,"color") == 0) changed.color = vector;
    else if (strcmp(name,"intensity") == 0) {
        if (!(value[0] >= 0 && value[0] <= 1)) return SULFUR_STATUS_INVALID_ARGUMENT;
        changed.intensity = (float)value[0];
    } else if (strcmp(name,"on") == 0) changed.enabled = value[0] != 0;
    else if (strcmp(name,"location") == 0) changed.position = (sulfur_vec3d){value[0],value[1],value[2]};
    else {
        status = sulfur_vec3f_normalize(vector,&changed.direction);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    if (runtime->mapped_model == NULL && node->scope == 0) {
        return sulfur_scene_instance_set_light(runtime->instance,light,&changed);
    }
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    for (uint32_t occurrence = state->occurrence; occurrence != UINT32_MAX;
         occurrence = sulfur_scene_next_occurrence(asset,node->definition,occurrence)) {
        status = sulfur_scene_instance_set_occurrence_light(runtime->instance,occurrence,&changed);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    state->light = changed;
    state->light_initialized = true;
    return status;
}

static sulfur_status update_route_texture(sulfur_x3d_runtime *runtime,uint32_t index,const char *name,const double *value)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    sulfur_texture_transform changed = runtime->nodes[index].texture;
    const sulfur_vec2f vector = {(float)value[0],(float)value[1]};
    if (strcmp(name,"center") == 0) changed.center = vector;
    else if (strcmp(name,"scale") == 0) changed.scale = vector;
    else if (strcmp(name,"translation") == 0) changed.offset = vector;
    else changed.rotation = (float)(value[0]*node->angle_unit);
    const sulfur_mat3f matrix = sulfur_texture_transform_matrix(changed);
    if (!sulfur_texture_transform_valid(changed) || !isfinite(matrix.m[2]) || !isfinite(matrix.m[5])) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < node->target_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_scene_instance_set_definition_texture_transform(runtime->instance,node->targets[i],&changed);
    }
    if (status == SULFUR_STATUS_SUCCESS) runtime->nodes[index].texture = changed;
    return status;
}

static sulfur_scene_bindable_kind route_bindable(enum x3d_route_node_kind kind)
{
    switch (kind) {
    case ROUTE_VIEW: return SULFUR_SCENE_BIND_VIEWPOINT;
    case ROUTE_NAVIGATION: return SULFUR_SCENE_BIND_NAVIGATION;
    case ROUTE_BACKGROUND: return SULFUR_SCENE_BIND_BACKGROUND;
    default: return SULFUR_SCENE_BIND_FOG;
    }
}

static sulfur_status bind_route_node(sulfur_x3d_runtime *runtime,uint32_t index,bool bind,double timestamp)
{
    const enum x3d_route_node_kind node_kind = runtime->model->route_nodes[index].kind;
    const sulfur_scene_bindable_kind kind = route_bindable(node_kind);
    const uint32_t before = sulfur_scene_instance_binding(runtime->instance,kind).occurrence;
    const uint32_t occurrence = runtime->nodes[index].occurrence;
    if (occurrence == UINT32_MAX) return SULFUR_STATUS_SUCCESS;
    sulfur_status status = sulfur_scene_instance_update_at(runtime->instance,timestamp);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = kind == SULFUR_SCENE_BIND_VIEWPOINT && bind ?
        sulfur_scene_instance_bind_viewpoint(runtime->instance,occurrence,runtime->root->aspect,SULFUR_SCENE_CAMERA_TELEPORT,timestamp,0) :
        sulfur_scene_instance_bind(runtime->instance,kind,occurrence,bind,timestamp);
    const uint32_t after = sulfur_scene_instance_binding(runtime->instance,kind).occurrence;
    if (status != SULFUR_STATUS_SUCCESS || before == after) return status;
    for (uint32_t i = 0; i < runtime->model->node_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const uint32_t candidate = runtime->nodes[i].occurrence;
        if (candidate == UINT32_MAX || (candidate != before && candidate != after)) continue;
        status = emit_route_field(runtime,i,"isBound",timestamp,
            &(const struct x3d_event_value){.count = 1,.scalar = {candidate == after}});
        if (status == SULFUR_STATUS_SUCCESS && candidate == after) {
            status = emit_route_field(runtime,i,"bindTime",timestamp,
                &(const struct x3d_event_value){.count = 1,.scalar = {timestamp}});
        }
    }
    return status;
}

static sulfur_status update_integer_sequence(sulfur_x3d_runtime *runtime, uint32_t index,
    const char *name, double time, const double *values, size_t count)
{
    const struct x3d_route_node *authored = &runtime->model->route_nodes[index];
    struct x3d_runtime_node *state = &runtime->nodes[index];
    const bool keys = strcmp(name, "key") == 0;
    if (keys || strcmp(name, "keyValue") == 0) {
        const sulfur_status status = sulfur_animation_validate_integer_sequence(values,count,keys);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        double *copy = count != 0 ? malloc(count*sizeof(*copy)) : NULL;
        if (count != 0 && copy == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        if (count != 0) memcpy(copy, values, count*sizeof(*copy));
        const unsigned slot = keys ? 0 : 1;
        free(state->sequence[slot]);
        state->sequence[slot] = copy;
        state->sequence_count[slot] = count;
        state->sequence_edited[slot] = true;
        state->sequence_index = 0;
        state->sequence_emitted = false;
        return SULFUR_STATUS_SUCCESS;
    }
    const size_t keys_count = state->sequence_edited[0] ? state->sequence_count[0] : authored->sequence_count[0];
    const size_t values_count = state->sequence_edited[1] ? state->sequence_count[1] : authored->sequence_count[1];
    if (keys_count == 0 || keys_count != values_count) return SULFUR_STATUS_SUCCESS;
    const bool seek = strcmp(name,"set_fraction") == 0;
    if (!seek && values[0] == 0) return SULFUR_STATUS_SUCCESS;
    const sulfur_animation_sequence_action action = seek ? SULFUR_ANIMATION_SEQUENCE_SEEK :
        strcmp(name,"next") == 0 ? SULFUR_ANIMATION_SEQUENCE_NEXT : SULFUR_ANIMATION_SEQUENCE_PREVIOUS;
    const double *key = state->sequence_edited[0] ? state->sequence[0] : authored->sequence[0];
    if (!sulfur_animation_step_sequence(key,keys_count,action,values[0],&state->sequence_index,
        &state->sequence_emitted)) return SULFUR_STATUS_SUCCESS;
    const double *samples = state->sequence_edited[1] ? state->sequence[1] : authored->sequence[1];
    return emit_route_field(runtime,index,"value_changed",time,
        &(const struct x3d_event_value){.count = 1,.scalar = {samples[state->sequence_index]}});
}

static sulfur_status update_route_atmosphere(sulfur_x3d_runtime *runtime,uint32_t index,
    const char *name,const struct x3d_event_value *payload)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    struct x3d_runtime_node *state = &runtime->nodes[index];
    const double *value = payload->count <= 4 ? payload->scalar : payload->values;
    const size_t count = payload->count;
    if (node->kind == ROUTE_BACKGROUND) {
        if (strcmp(name,"transparency") == 0)
            return sulfur_scene_instance_set_definition_background_transparency(runtime->instance,node->definition,(float)value[0]);
        const sulfur_environment_backdrop *backdrop = sulfur_scene_instance_definition_backdrop(runtime->instance,node->definition);
        if (backdrop == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
        const bool ground = strncmp(name,"ground",6) == 0;
        const bool colors = token_in("skyColor groundColor",name);
        const uint32_t stops_count = ground ? backdrop->ground_count : backdrop->sky_count;
        const sulfur_environment_color_stop *previous = ground ? backdrop->ground : backdrop->sky;
        const size_t angles = stops_count != 0 ? stops_count-1 : 0;
        if ((colors && (count % 3 != 0 || (count != (size_t)stops_count*3 && (stops_count > 1 || count > 3)))) ||
            (!colors && count != angles)) {
            char message[120];
            if (colors) snprintf(message,sizeof(message),"Received %zu colors for %zu angles. Expected %zu colors.",
                count/3,angles,angles+1);
            else snprintf(message,sizeof(message),"Received %zu angles for %u colors. Expected %zu angles.",count,
                stops_count,angles);
            runtime_diagnostic(runtime,index,SULFUR_X3D_DIAGNOSTIC_RUNTIME_UPDATE,name,NULL,message);
            return SULFUR_STATUS_INVALID_RANGE;
        }
        const uint32_t total = colors ? (uint32_t)(count/3) : stops_count;
        sulfur_environment_color_stop stops[1024];
        if (total > sizeof(stops)/sizeof(*stops)) return SULFUR_STATUS_INVALID_RANGE;
        for (uint32_t i = 0; i < total; ++i) {
            stops[i] = i < stops_count ? previous[i] : (sulfur_environment_color_stop){0};
            if (colors) {
                const double *rgb = value + 3*i;
                if (rgb[0] < 0 || rgb[0] > 1 || rgb[1] < 0 || rgb[1] > 1 || rgb[2] < 0 || rgb[2] > 1)
                    return SULFUR_STATUS_INVALID_RANGE;
                stops[i].color = (sulfur_vec3f){(float)rgb[0],(float)rgb[1],(float)rgb[2]};
            } else if (i != 0) {
                stops[i].angle = (float)(value[i-1]*node->angle_unit);
            }
        }
        return sulfur_scene_instance_set_definition_gradient(runtime->instance,node->definition,ground,stops,total);
    }
    if (node->kind == ROUTE_FOG) {
        sulfur_fog fog = state->fog;
        if (strcmp(name,"visibilityRange") == 0) fog.visibility_range = (float)value[0];
        else if (strcmp(name,"enabled") == 0) fog.enabled = value[0] != 0;
        else if (strcmp(name,"fogType") == 0) {
            if (payload->text == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
            if (strcmp(payload->text,"LINEAR") == 0) fog.mode = SULFUR_FOG_LINEAR;
            else if (strcmp(payload->text,"EXPONENTIAL") == 0) fog.mode = SULFUR_FOG_EXPONENTIAL;
            else return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        else fog.color = (sulfur_vec3f){(float)value[0],(float)value[1],(float)value[2]};
        const sulfur_status status = sulfur_scene_instance_set_definition_fog(runtime->instance,node->definition,&fog);
        if (status == SULFUR_STATUS_SUCCESS) state->fog = fog;
        return status;
    }
    sulfur_scene_navigation nav = state->navigation;
    if (strcmp(name,"headlight") == 0) nav.headlight = value[0] != 0;
    else if (strcmp(name,"speed") == 0) nav.speed = value[0];
    else if (strcmp(name,"visibilityLimit") == 0) nav.visibility_limit = value[0];
    else if (strcmp(name,"transitionTime") == 0) nav.transition_time = value[0];
    else {
        if (count != 3) return SULFUR_STATUS_INVALID_ARGUMENT;
        nav.radius = value[0];
        nav.eye_height = value[1];
        nav.step_height = value[2];
    }
    const sulfur_status status = sulfur_scene_instance_set_definition_navigation(runtime->instance,node->definition,&nav);
    if (status == SULFUR_STATUS_SUCCESS) state->navigation = nav;
    return status;
}

static sulfur_status update_nurbs_geometry(sulfur_x3d_runtime *runtime, uint32_t mesh,
    const struct x3d_mesh *original, const double *values, size_t count);

static void release_indexed_geometry(void *owner)
{
    struct x3d_mesh *mesh = owner;
    sulfur_mesh_destroy(mesh->explicit_mesh);
    free(mesh);
}

static sulfur_status replace_indexed_geometry(sulfur_x3d_runtime *runtime, const struct x3d_route_node *node,
    const sulfur_x3d_field *points, const sulfur_x3d_field *indices, const struct x3d_mesh **updated)
{
    const sulfur_x3d_node *source = sulfur_x3d_get_node(node->document,node->document_node);
    const struct x3d_geometry_type *type = explicit_geometry(source->type);
    const sulfur_x3d_field empty = {.name = type->index,.type = SULFUR_X3D_MFINT32,.tuple_size = 1};
    if (points == NULL) points = sulfur_x3d_find_field(node->document,node->binding->published.coord,"point");
    if (points == NULL || points->count == 0) indices = &empty;

    sulfur_x3d_config config;
    sulfur_x3d_config_default(&config);
    config.composition.max_geometry_bytes = 64U << 20;
    const sulfur_x3d_config *authored = sulfur_x3d_get_config(node->document);
    config.allow_nonplanar_polygons = authored->allow_nonplanar_polygons;
    config.recover_malformed_assets = authored->recover_malformed_assets;
    sulfur_x3d scratch = {0};
    struct composition composition = {.config = &config,.root = &scratch};
    struct x3d_binding binding = {0};
    struct conversion conversion = {.document = node->document,.model = &scratch,.composition = &composition,
        .angle_unit = node->angle_unit,.length_unit = 1,.edited_points = points,
        .edited_indices = indices,.edited_geometry_binding = &binding,
        .edited_origin = node->generated_mesh->rebased ? &node->generated_mesh->origin : NULL};
    struct x3d_mesh *mesh = calloc(1,sizeof(*mesh));
    if (mesh == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_status status = explicit_mesh_from_document(&conversion,source,type,mesh);
    size_t bytes = sizeof(*mesh);
    if (status == SULFUR_STATUS_SUCCESS && mesh->explicit_mesh != NULL) {
        sulfur_mesh_memory memory;
        status = sulfur_mesh_get_memory(mesh->explicit_mesh,&memory);
        if (status == SULFUR_STATUS_SUCCESS) bytes += memory.retained_bytes;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const uint32_t slot = node->generated_mesh_index;
        const sulfur_mesh_asset *original = &sulfur_scene_instance_mesh_resource(runtime->instance,slot,NULL)->geometry;
        mesh->sections[0] = mesh->asset.sections[0];
        mesh->sections[0].material = original->sections[0].material;
        mesh->asset.sections = mesh->sections;
        status = sulfur_scene_instance_replace_mesh_geometry(runtime->instance,slot,&mesh->asset,bytes,mesh,
            release_indexed_geometry);
    }
    if (status != SULFUR_STATUS_SUCCESS) release_indexed_geometry(mesh);
    else *updated = mesh;
    free((void *)scratch.info.diagnostics);
    return status;
}

static sulfur_status update_indexed_geometry(sulfur_x3d_runtime *runtime, uint32_t index,
    const double *values, size_t count, bool coordinates)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    if (node->generated_mesh == NULL || node->generated_mesh_index == UINT32_MAX) return SULFUR_STATUS_UNSUPPORTED;
    struct x3d_runtime_node *state = &runtime->nodes[index];
    sulfur_x3d_field *edited = coordinates ? &state->edited_points : &state->edited_indices;
    const size_t width = coordinates ? 3 : 1;
    const size_t element_bytes = coordinates ? sizeof(double) : sizeof(int32_t);
    const size_t old_bytes = edited->count * width * element_bytes;
    if (count % width != 0 || count / width > X3D_GEOMETRY_ITEMS ||
        count > ((16U << 20) - runtime->root->indexed_edit_bytes + old_bytes) / element_bytes)
        return SULFUR_STATUS_INVALID_RANGE;
    const size_t bytes = count * element_bytes;
    sulfur_x3d_field next = {.name = coordinates ? "point" : explicit_geometry(node->node_type)->index,
        .type = coordinates ? (node->generated_mesh->rebased ? SULFUR_X3D_MFVEC3D : SULFUR_X3D_MFVEC3F) :
            SULFUR_X3D_MFINT32,.count = count/width,.tuple_size = width};
    void *data = bytes == 0 ? NULL : malloc(bytes);
    if (bytes != 0 && data == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    if (coordinates) {
        if (bytes != 0) memcpy(data,values,bytes);
        next.value.numbers = data;
    } else {
        int32_t *indices = data;
        for (size_t i = 0; i < count; ++i) {
            if (!(values[i] >= -1 && values[i] <= INT32_MAX) || trunc(values[i]) != values[i]) {
                free(data);
                return SULFUR_STATUS_INVALID_RANGE;
            }
            indices[i] = (int32_t)values[i];
        }
        next.value.integers = data;
    }
    const sulfur_x3d_field *points = coordinates ? &next : state->edited_points.name != NULL ? &state->edited_points : NULL;
    const sulfur_x3d_field *indices = !coordinates ? &next : state->edited_indices.name != NULL ? &state->edited_indices : NULL;
    const sulfur_status status = replace_indexed_geometry(runtime,node,points,indices,&state->indexed_mesh);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(data);
        return status;
    }
    state->indexed_revision = sulfur_scene_instance_mesh_geometry_revision(runtime->instance,node->generated_mesh_index);
    if (coordinates) free((void *)edited->value.numbers);
    else free((void *)edited->value.integers);
    *edited = next;
    runtime->root->indexed_edit_bytes = runtime->root->indexed_edit_bytes - old_bytes + bytes;
    return SULFUR_STATUS_SUCCESS;
}

static void release_text_geometry(void *owner)
{
    struct x3d_mesh *mesh = owner;
    sulfur_spatial_text_destroy(&mesh->text);
    free(mesh);
}

static sulfur_status update_route_text(sulfur_x3d_runtime *runtime,uint32_t index,const struct x3d_event_value *value)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    const struct x3d_mesh *source = node->generated_mesh;
    if (source == NULL || source->text_font == NULL || node->generated_mesh_index == UINT32_MAX)
        return SULFUR_STATUS_UNSUPPORTED;
    struct x3d_runtime_node *state = &runtime->nodes[index];
    const char *lines[1024];
    if (value->count > sizeof(lines)/sizeof(*lines) ||
        value->bytes > (4U << 20)-runtime->root->text_edit_bytes+state->edited_text_bytes ||
        ((value->count != 0 || value->bytes != 0) && value->strings == NULL)) return SULFUR_STATUS_INVALID_RANGE;
    if (state->text_edited && state->edited_text_count == value->count && state->edited_text_bytes == value->bytes &&
        (value->bytes == 0 || memcmp(state->edited_text,value->strings,value->bytes) == 0)) return SULFUR_STATUS_SUCCESS;
    size_t used = 0;
    for (size_t i = 0; i < value->count; ++i) {
        const char *line = value->strings+used;
        const char *end = memchr(line,0,value->bytes-used);
        if (end == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
        lines[i] = line;
        used = (size_t)(end-value->strings)+1;
    }
    if (used != value->bytes) return SULFUR_STATUS_INVALID_ARGUMENT;
    char *input = used != 0 ? malloc(used) : NULL;
    if (used != 0 && input == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    if (input != NULL) memcpy(input,value->strings,used);
    struct x3d_mesh *edited = calloc(1,sizeof(*edited));
    if (edited == NULL) {
        free(input);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_x3d_field *lengths = sulfur_x3d_find_field(node->document,node->document_node,"length");
    const sulfur_mesh_limits limits = {.max_indices = 262144,.max_retained_bytes = 16U << 20,.max_temporary_bytes = 32U << 20};
    sulfur_status status = sulfur_spatial_text_build(source->text_font,lines,value->count,
        lengths != NULL ? lengths->value.numbers : NULL,lengths != NULL ? lengths->count : 0,
        &source->text_layout,&limits,&edited->text);
    size_t bytes = sizeof(*edited)+edited->text.line_count*sizeof(*edited->text.lines);
    if (status == SULFUR_STATUS_SUCCESS && edited->text.mesh != NULL) {
        edited->asset = *sulfur_mesh_view(edited->text.mesh);
        sulfur_mesh_memory memory;
        status = sulfur_mesh_get_memory(edited->text.mesh,&memory);
        if (status == SULFUR_STATUS_SUCCESS) bytes += memory.retained_bytes;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const uint32_t slot = node->generated_mesh_index;
        edited->sections[0] = sulfur_scene_instance_mesh_resource(runtime->instance,slot,NULL)->geometry.sections[0];
        edited->sections[0].first_index = 0;
        edited->sections[0].index_count = edited->asset.index_count;
        edited->asset.sections = edited->sections;
        edited->asset.section_count = 1;
        status = sulfur_scene_instance_replace_mesh_geometry(runtime->instance,slot,&edited->asset,bytes,edited,release_text_geometry);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        free(input);
        release_text_geometry(edited);
        return status;
    }
    free(state->edited_text);
    runtime->root->text_edit_bytes = runtime->root->text_edit_bytes-state->edited_text_bytes+used;
    state->edited_text = input;
    state->edited_text_bytes = used;
    state->edited_text_count = value->count;
    state->text_edited = true;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status update_route_geometry(sulfur_x3d_runtime *runtime,const struct x3d_route_node *node,
    const double *values,size_t count)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    const bool elevation = node->kind == ROUTE_ELEVATION;
    const bool positions = node->kind != ROUTE_NORMAL;
    const struct x3d_mesh *generated = node->generated_mesh;
    if (elevation && (generated == NULL || count != generated->elevation_count))
        return SULFUR_STATUS_INVALID_RANGE;
    for (uint32_t target = 0; target < (elevation ? 1U : node->target_count); ++target) {
        uint32_t mesh = node->generated_mesh_index;
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        if (!elevation) {
            const uint32_t occurrence = sulfur_scene_next_occurrence(asset,node->targets[target],UINT32_MAX);
            if (occurrence == UINT32_MAX) continue;
            status = sulfur_scene_instance_get_associations(runtime->instance,occurrence,&mesh,NULL,NULL);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        const struct x3d_mesh *original = elevation ? generated : node->target_meshes[target];
        uint32_t polygon_node = UINT32_MAX;
        if (!elevation && original != NULL && original->animated_polygon && !original->script_geometry) {
            for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
                const struct x3d_route_node *candidate = &runtime->model->route_nodes[i];
                if (candidate->kind == ROUTE_INDEX && candidate->scope == node->scope &&
                    candidate->generated_mesh == original && candidate->generated_mesh_index == mesh) {
                    polygon_node = i;
                    const struct x3d_runtime_node *updated = &runtime->nodes[i];
                    if (updated->indexed_mesh != NULL && updated->indexed_revision ==
                        sulfur_scene_instance_mesh_geometry_revision(runtime->instance,mesh)) {
                        original = updated->indexed_mesh;
                    }
                    break;
                }
            }
        }
        if (!elevation && positions && original != NULL && original->script_geometry) {
            bool handled = false;
            for (uint32_t previous = 0; previous < target; ++previous)
                handled |= node->target_meshes[previous] == original;
            if (handled) continue;
            for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
                const struct x3d_route_node *candidate = &runtime->model->route_nodes[i];
                if (candidate->kind == ROUTE_INDEX && candidate->scope == node->scope &&
                    candidate->generated_mesh == original) {
                    status = update_indexed_geometry(runtime,i,values,count,true);
                    handled = true;
                    break;
                }
            }
            if (!handled) return SULFUR_STATUS_UNSUPPORTED;
            if (status != SULFUR_STATUS_SUCCESS) return status;
            continue;
        }
        if (!elevation && count != (size_t)node->authored_count*3) return SULFUR_STATUS_INVALID_RANGE;
        if (original != NULL && original->nurbs != NULL && positions) {
            status = update_nurbs_geometry(runtime,mesh,original,values,count);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            continue;
        }
        if (original == NULL || original->explicit_mesh == NULL) return SULFUR_STATUS_UNSUPPORTED;
        sulfur_mesh_mappings mappings;
        status = sulfur_mesh_get_mappings(original->explicit_mesh,&mappings);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (mappings.attribute_origins == NULL || mappings.vertex_count == 0) return SULFUR_STATUS_UNSUPPORTED;
        if (mappings.vertex_count > runtime->vertex_capacity) {
            sulfur_vec3f *grown = realloc(runtime->vertices,mappings.vertex_count*sizeof(*grown));
            if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            runtime->vertices = grown;
            grown = realloc(runtime->normals,mappings.vertex_count*sizeof(*grown));
            if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            runtime->normals = grown;
            runtime->vertex_capacity = mappings.vertex_count;
        }
        if (elevation) {
            for (uint32_t i = 0; i < mappings.vertex_count; ++i) {
                const size_t at = mappings.attribute_origins[i].position;
                if (at >= count) return SULFUR_STATUS_INVALID_RANGE;
                runtime->vertices[i] = (sulfur_vec3f){(float)(at % original->elevation_columns)*original->elevation_dx,
                    (float)values[at],(float)(at / original->elevation_columns)*original->elevation_dz};
            }
        } else {
            status = sulfur_mesh_map_vertex_vectors(original->explicit_mesh,values,count/3,!positions,
                original->origin,runtime->vertices,mappings.vertex_count);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        const sulfur_mesh_asset *geometry = &sulfur_scene_instance_mesh_resource(runtime->instance,mesh,NULL)->geometry;
        if (positions && polygon_node != UINT32_MAX) {
            status = sulfur_mesh_validate_polygon_positions(original->explicit_mesh, runtime->vertices,
                mappings.vertex_count, original->reverse_winding);
            if (status == SULFUR_STATUS_INVALID_PROGRAM) {
                status = update_indexed_geometry(runtime,polygon_node,values,count,true);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                continue;
            }
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        const sulfur_vec3f *normals = positions ? NULL : runtime->vertices;
        if (positions && geometry->normals != NULL && polygon_node != UINT32_MAX) {
            status = sulfur_mesh_deformed_polygon_normals(original->explicit_mesh, runtime->vertices,
                geometry->normals, runtime->normals, mappings.vertex_count);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            normals = runtime->normals;
        } else if (positions && geometry->normals != NULL) {
            bool generated = false;
            for (uint32_t i = 0; mappings.normal_domains != NULL && i < mappings.vertex_count; ++i) {
                generated |= mappings.normal_domains[i] != 0;
            }
            if (generated) {
                status = sulfur_mesh_deformed_normals(original->explicit_mesh,runtime->vertices,
                    geometry->normals,runtime->normals,mappings.vertex_count);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                normals = runtime->normals;
            }
        }
        status = sulfur_scene_instance_set_mesh_attributes(runtime->instance,mesh,
            positions ? runtime->vertices : NULL,normals,mappings.vertex_count);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status replace_generated_geometry(sulfur_x3d_runtime *runtime, uint32_t mesh,
    const struct x3d_mesh *original, sulfur_primitive_mesh *primitive, size_t limit, size_t field_bytes)
{
    const bool extruded = original->extrusion != NULL;
    const sulfur_status status = sulfur_scene_instance_replace_primitive(runtime->instance,mesh,&primitive,0,
        original->solid,extruded,extruded,field_bytes,limit);
    sulfur_primitive_mesh_destroy(primitive);
    return status;
}

static sulfur_status update_nurbs_geometry(sulfur_x3d_runtime *runtime, uint32_t mesh,
    const struct x3d_mesh *original, const double *values, size_t count)
{
    const struct x3d_nurbs_geometry *geometry = original->nurbs;
    sulfur_nurbs_surface surface = geometry->control.surface;
    const uint32_t columns = geometry->control.authored_dimensions[0], rows = geometry->control.authored_dimensions[1];
    const size_t required = (size_t)columns * rows;
    const size_t stored = (size_t)surface.u.count * surface.v.count;
    if (count < required * 3) return SULFUR_STATUS_INVALID_RANGE;
    sulfur_vec3d *points = malloc(stored*sizeof(*points));
    if (points == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    for (uint32_t v = 0; v < surface.v.count; ++v) {
        for (uint32_t u = 0; u < surface.u.count; ++u) {
            const uint32_t j = surface.v.count > rows ? v % (rows-1) : v;
            const uint32_t i = surface.u.count > columns ? u % (columns-1) : u;
            const size_t at = (size_t)v * surface.u.count + u;
            const double weight = surface.weights != NULL ? surface.weights[at] : 1;
            const double *p = values + ((size_t)j * columns + i)*3;
            points[at] = (sulfur_vec3d){p[0]/weight,p[1]/weight,p[2]/weight};
        }
    }
    surface.control_points = points;
    sulfur_nurbs_tessellation settings = geometry->settings;
    settings.limits.max_retained_bytes = 64U << 20;
    sulfur_primitive_mesh *primitive = NULL;
    sulfur_status status = sulfur_nurbs_surface_tessellate(&surface,&settings,&primitive);
    if (status == SULFUR_STATUS_SUCCESS)
        status = replace_generated_geometry(runtime,mesh,original,primitive,64U << 20,0);
    free(points);
    return status;
}

static sulfur_status update_extrusion(sulfur_x3d_runtime *runtime, uint32_t index, const char *name,
    const double *values, size_t count)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    if (node->generated_mesh == NULL || node->generated_mesh->extrusion == NULL) return SULFUR_STATUS_UNSUPPORTED;
    const unsigned field = strcmp(name,"set_crossSection") == 0 ? 0 : strcmp(name,"set_spine") == 0 ? 1 :
        strcmp(name,"set_scale") == 0 ? 2 : 3;
    const unsigned components[] = {2,3,2,4};
    const size_t tuples = count / components[field];
    if (count % components[field] != 0 || tuples > (field == 0 ? 4096U : X3D_GEOMETRY_ITEMS)) return SULFUR_STATUS_INVALID_RANGE;
    struct x3d_extrusion *edit = runtime->nodes[index].extrusion;
    if (edit == NULL) {
        edit = calloc(1,sizeof(*edit));
        if (edit == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        edit->desc = node->generated_mesh->extrusion->desc;
        runtime->nodes[index].extrusion = edit;
    }
    const sulfur_primitive_extrusion_desc *previous = &edit->desc;
    const uint32_t counts[] = {previous->cross_section_count,previous->spine_count,previous->scale_count,previous->orientation_count};
    const void *const previous_values[] = {previous->cross_section,previous->spine,previous->scales,previous->orientations};
    const size_t sizes[] = {sizeof(sulfur_vec2d),sizeof(sulfur_vec3d),sizeof(sulfur_vec2d),sizeof(sulfur_vec4d)};
    const sulfur_x3d_config *authored = sulfur_x3d_get_config(node->document);
    const sulfur_x3d_runtime *root = runtime->root;
    const size_t composition_limit = root->model->composition_limits.max_geometry_bytes;
    const size_t retained = root->inline_retained[0];
    const size_t limit = retained >= composition_limit ? 0 : composition_limit - retained;
    const size_t geometry_limit = limit < authored->composition.max_geometry_bytes ? limit :
        authored->composition.max_geometry_bytes;
    size_t field_bytes = sizeof(*edit) + tuples * sizes[field];
    for (unsigned i = 0; i < 4; ++i) {
        if (i != field && edit->fields[i] != NULL) field_bytes += counts[i] * sizes[i];
    }
    if (field_bytes >= geometry_limit) return SULFUR_STATUS_INVALID_RANGE;
    void *data = tuples == 0 ? NULL : calloc(tuples,sizes[field]);
    if (tuples != 0 && data == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_primitive_extrusion_desc desc = edit->desc;
    if (field == 1) {
        sulfur_vec3d *path = data;
        for (size_t i = 0; i < tuples; ++i) path[i] = coordinate_value(values+i*3);
        desc.spine = path;
        desc.spine_count = (uint32_t)tuples;
        desc.closed_spine = tuples > 1 && path[0].x == path[tuples-1].x && path[0].y == path[tuples-1].y && path[0].z == path[tuples-1].z;
    } else if (field == 3) {
        sulfur_vec4d *rotations = data;
        for (size_t i = 0; i < tuples; ++i) {
            const double *r = values+i*4;
            rotations[i] = (sulfur_vec4d){r[0],r[1],r[2],r[3]*node->angle_unit};
        }
        desc.orientations = rotations;
        desc.orientation_count = (uint32_t)tuples;
    } else {
        sulfur_vec2d *pairs = data;
        for (size_t i = 0; i < tuples; ++i) pairs[i] = (sulfur_vec2d){values[2*i],values[2*i+1]};
        if (field == 0) {
            desc.cross_section = pairs;
            desc.cross_section_count = (uint32_t)tuples;
            desc.closed_profile = tuples > 1 && pairs[0].x == pairs[tuples-1].x && pairs[0].y == pairs[tuples-1].y;
        } else {
            desc.scales = pairs;
            desc.scale_count = (uint32_t)tuples;
        }
    }
    if (tuples == counts[field] && (tuples == 0 || memcmp(data,previous_values[field],tuples*sizes[field]) == 0)) {
        free(data);
        return SULFUR_STATUS_SUCCESS;
    }
    const size_t available = geometry_limit - field_bytes;
    if (desc.max_retained_bytes > available) desc.max_retained_bytes = available;
    asset_deadline deadline = asset_deadline_start(authored->composition.max_duration_ms,NULL,NULL);
    const sulfur_extrusion_options options = {.split_touching_caps = authored->recover_malformed_assets,
        .cancelled = extrusion_deadline, .cancel_user = &deadline};
    sulfur_extrusion_result result;
    sulfur_primitive_mesh *primitive = NULL;
    sulfur_status status = sulfur_primitive_extrusion_ex(&desc,NULL,&options,&primitive,&result);
    if (status == SULFUR_STATUS_SUCCESS)
        status = replace_generated_geometry(runtime,node->generated_mesh_index,node->generated_mesh,primitive,
            geometry_limit,field_bytes);
    if (status != SULFUR_STATUS_SUCCESS && result.failure != SULFUR_EXTRUSION_VALID) {
        char reason[192];
        (void)extrusion_diagnostic(&result, reason, sizeof(reason));
        runtime_diagnostic(runtime,index,SULFUR_X3D_DIAGNOSTIC_RUNTIME_UPDATE,name,NULL,reason);
    } else if (status == SULFUR_STATUS_SUCCESS && result.split_caps != 0) {
        sulfur_x3d_document_diagnostic recovered = runtime_diagnostic_value(runtime,index,
            SULFUR_X3D_DIAGNOSTIC_FIELD,name,NULL,extrusion_split_message(result.split_caps));
        recovered.recovered = true;
        record_runtime_diagnostic(runtime->root,&recovered);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        free(edit->fields[field]);
        edit->fields[field] = data;
        desc.max_retained_bytes = previous->max_retained_bytes;
        edit->desc = desc;
    } else {
        free(data);
    }
    return status;
}

static sulfur_status sensor_emit(sulfur_x3d_runtime *runtime,uint32_t index,const char *name,double timestamp,
    const struct x3d_event_value *value)
{
    struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
    if (sensor == NULL) return SULFUR_STATUS_SUCCESS;
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    const sulfur_x3d_field_definition *field = sulfur_x3d_find_field_definition(node->node_type,name,node->major);
    if (field == NULL) return sensor->config.kind == SENSOR_ANCHOR ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_x3d_sensor_info *info = &sensor->info;
    info->field = field->name;
    info->type = field->type;
    info->timestamp = timestamp;
    info->components = value->count;
    memcpy(info->value,value->scalar,sizeof(info->value));
    copy_sensor_text(info->text,sizeof(info->text),value->text);
    ++info->outputs;
    sulfur_x3d_sensor_output *output = &runtime->recent[runtime->recent_count++ % X3D_SENSOR_OUTPUT_LIMIT];
    *output = (sulfur_x3d_sensor_output){.field = field->name,.sensor = sensor->index,.type = field->type,
        .timestamp = timestamp,.components = value->count};
    memcpy(output->value,value->scalar,sizeof(output->value));
    copy_sensor_text(output->text,sizeof(output->text),value->text);
    return emit_route_field(runtime,index,name,timestamp,value);
}

static sulfur_status sensor_number(sulfur_x3d_runtime *runtime,uint32_t index,const char *field,double time,double value)
{
    return sensor_emit(runtime,index,field,time,&(const struct x3d_event_value){.count = 1,.scalar = {value}});
}

static sulfur_status sensor_vector(sulfur_x3d_runtime *runtime,uint32_t index,const char *field,double time,sulfur_vec3d value)
{
    return sensor_emit(runtime,index,field,time,&(const struct x3d_event_value){.count = 3,.scalar = {value.x,value.y,value.z}});
}

static sulfur_status sensor_rotation(sulfur_x3d_runtime *runtime,uint32_t index,const char *field,double time,sulfur_quatd value)
{
    sulfur_vec3d axis = {0,1,0};
    double angle = 0;
    if (sulfur_quatd_to_axis_angle(value,&axis,&angle) != SULFUR_STATUS_SUCCESS) return SULFUR_STATUS_INVALID_ARGUMENT;
    angle /= runtime->model->route_nodes[index].angle_unit;
    return sensor_emit(runtime,index,field,time,&(const struct x3d_event_value){.count = 4,.scalar = {axis.x,axis.y,axis.z,angle}});
}

static sulfur_status sensor_active(sulfur_x3d_runtime *runtime,uint32_t index,double time,bool active)
{
    struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
    if (sensor->info.active == active) return SULFUR_STATUS_SUCCESS;
    sensor->info.active = active;
    return sensor_number(runtime,index,"isActive",time,active);
}

static sulfur_status sensor_over(sulfur_x3d_runtime *runtime,uint32_t index,double time,bool over)
{
    struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
    if (sensor->info.over == over) return SULFUR_STATUS_SUCCESS;
    sensor->info.over = over;
    return sensor_number(runtime,index,"isOver",time,over);
}

static bool is_keyboard_sensor(enum x3d_sensor_kind kind)
{
    return kind == SENSOR_KEY || kind == SENSOR_STRING;
}

static bool is_pointing_sensor(enum x3d_sensor_kind kind)
{
    return (kind >= SENSOR_TOUCH && kind <= SENSOR_SPHERE) || kind == SENSOR_ANCHOR;
}

static bool is_region_sensor(enum x3d_sensor_kind kind)
{
    return kind >= SENSOR_PROXIMITY && kind <= SENSOR_TRANSFORM;
}

static sulfur_status clear_keyboard_sensor(sulfur_x3d_runtime *runtime,uint32_t index,double time)
{
    struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
    if (sensor->entered != NULL) sensor->entered[0] = '\0';
    sensor->entered_size = 0;
    const unsigned masks[] = {SULFUR_INPUT_MOD_SHIFT,SULFUR_INPUT_MOD_CONTROL,SULFUR_INPUT_MOD_ALT};
    const char *const names[] = {"shiftKey","controlKey","altKey"};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (sensor->config.kind == SENSOR_KEY) {
        for (unsigned i = 0; status == SULFUR_STATUS_SUCCESS && i < 3; ++i) {
            if (runtime->modifiers & masks[i]) status = sensor_number(runtime,index,names[i],time,0);
        }
    }
    memset(runtime->held,0,sizeof(runtime->held));
    runtime->modifiers = 0;
    if (status == SULFUR_STATUS_SUCCESS) status = sensor_active(runtime,index,time,false);
    return status;
}

enum { X3D_HIERARCHY_REFERENCES = 4096, X3D_URL_BYTES = 65536, X3D_URL_COUNT = 128 };

static bool definition_reference(const sulfur_x3d_runtime *runtime,uint32_t definition,uint32_t scope)
{
    const sulfur_x3d *model = runtime->model;
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    const uint32_t local = definition-runtime->mapping.definition;
    return local < model->definition_ref_count && model->definition_refs[local].node.scope == scope &&
        model->definition_refs[local].node.source_node != UINT32_MAX &&
        sulfur_scene_get_definition(asset->native_scene,definition) != NULL;
}

static bool audio_feedback_target(const sulfur_x3d_runtime *runtime,uint32_t parent,uint32_t child)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    for (uint32_t occurrence = sulfur_scene_next_occurrence(asset,parent,UINT32_MAX); occurrence != UINT32_MAX;
        occurrence = sulfur_scene_next_occurrence(asset,parent,occurrence)) {
        bool delayed = false;
        for (uint32_t p = occurrence; p != UINT32_MAX; p = sulfur_scene_instance_parent(runtime->instance,p)) {
            uint32_t definition;
            if (sulfur_scene_get_occurrence_definition(asset,p,&definition) != SULFUR_STATUS_SUCCESS) break;
            uint32_t group = runtime_sound(runtime,definition);
            if (group == UINT32_MAX || runtime->sounds[group].processor.kind == 0) break;
            delayed |= runtime->sounds[group].processor.kind == SULFUR_AUDIO_NODE_DELAY;
            if (definition == child && delayed) return true;
        }
    }
    return false;
}

static sulfur_status update_group_children(sulfur_x3d_runtime *runtime,uint32_t index,const char *field,double time,
    const struct x3d_event_value *payload)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    const bool audio = node->kind == ROUTE_AUDIO_PROCESSOR || node->kind == ROUTE_SOUND;
    if ((!grouping_node(node->node_type) && !audio) || payload->count > X3D_HIERARCHY_REFERENCES ||
        sulfur_scene_get_definition(asset->native_scene,node->definition) == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    const bool joint = strcmp(node->node_type,"HAnimJoint") == 0;
    for (size_t i = 0; i < payload->count; ++i) {
        if (!definition_reference(runtime,payload->nodes[i],node->scope)) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (audio && runtime_clip(runtime,payload->nodes[i]) == UINT32_MAX &&
            runtime_sound(runtime,payload->nodes[i]) == UINT32_MAX) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (joint && !sulfur_scene_get_definition(asset->native_scene,payload->nodes[i])->joint &&
            !runtime->model->definition_refs[payload->nodes[i]-runtime->mapping.definition].hanim_segment) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    const sulfur_scene_child_edit edit = strcmp(field,"addChildren") == 0 ? SULFUR_SCENE_CHILD_ADD :
        strcmp(field,"removeChildren") == 0 ? SULFUR_SCENE_CHILD_REMOVE : SULFUR_SCENE_CHILD_REPLACE;
    uint32_t children[X3D_HIERARCHY_REFERENCES], used;
    uint32_t ordinary[X3D_HIERARCHY_REFERENCES], feedback[SULFUR_AUDIO_MAX_CHANNELS];
    uint32_t ordinary_count = 0, feedback_count = 0;
    const uint32_t group = audio ? runtime_sound(runtime,node->definition) : UINT32_MAX;
    struct x3d_audio_processor *processor = group != UINT32_MAX ? &runtime->sounds[group].processor : NULL;
    const bool replacing_inputs = processor != NULL && strcmp(field,"children") == 0;
    const uint32_t *inputs = payload->nodes;
    uint32_t input_count = (uint32_t)payload->count;
    uint32_t *new_feedback = NULL;
    if (replacing_inputs) {
        if (processor->kind == SULFUR_AUDIO_NODE_CHANNEL_MERGER && input_count > SULFUR_AUDIO_MAX_CHANNELS)
            return SULFUR_STATUS_INVALID_RANGE;
        for (uint32_t i = 0; i < input_count; ++i) {
            if (processor->kind != 0 && processor->kind != SULFUR_AUDIO_NODE_CHANNEL_MERGER &&
                audio_feedback_target(runtime,node->definition,inputs[i])) {
                if (feedback_count == SULFUR_AUDIO_MAX_CHANNELS) return SULFUR_STATUS_INVALID_RANGE;
                feedback[feedback_count++] = inputs[i]-runtime->mapping.definition;
            } else ordinary[ordinary_count++] = inputs[i];
        }
        if (feedback_count != 0) {
            new_feedback = malloc(feedback_count*sizeof(*new_feedback));
            if (new_feedback == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            memcpy(new_feedback,feedback,feedback_count*sizeof(*new_feedback));
        }
    }
    bool changed;
    const sulfur_status status = sulfur_scene_instance_edit_child_set(runtime->instance,node->definition,edit,
        replacing_inputs ? ordinary : inputs,replacing_inputs ? ordinary_count : input_count,
        children,X3D_HIERARCHY_REFERENCES,&used,&changed);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(new_feedback);
        return status;
    }
    if (replacing_inputs) {
        const bool feedback_changed = feedback_count != processor->feedback_count ||
            (feedback_count != 0 && memcmp(feedback,processor->feedback_inputs,feedback_count*sizeof(*feedback)) != 0);
        const struct x3d_audio_processor *authored = &runtime->model->sounds[group].processor;
        if (processor->feedback_inputs != authored->feedback_inputs) free(processor->feedback_inputs);
        processor->feedback_inputs = new_feedback;
        processor->feedback_count = feedback_count;
        processor->input_count = used+feedback_count;
        if (feedback_changed) {
            runtime->voices_prepared = false;
            changed = true;
        }
        if (changed) return emit_route_field(runtime,index,"children",time,payload);
    }
    if (!changed) return SULFUR_STATUS_SUCCESS;
    uint32_t out = 0;
    for (uint32_t i = 0; i < used; ++i) {
        if (definition_reference(runtime,children[i],node->scope)) children[out++] = children[i];
    }
    return emit_route_field(runtime,index,"children",time,&(const struct x3d_event_value){.nodes = children,.count = out});
}

static sulfur_status update_sensor_input(sulfur_x3d_runtime *runtime,uint32_t index,const char *name,
    double time,const struct x3d_event_value *value)
{
    struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
    if (sensor == NULL) return SULFUR_STATUS_UNSUPPORTED;
    struct x3d_sensor_config *config = &sensor->config;
    const double *v = value->scalar;
    const sulfur_vec3d vector = {v[0],v[1],v[2]};
    const double unit = runtime->model->route_nodes[index].angle_unit;
    if (strcmp(name,"targetObject") == 0) {
        if (value->count == 0) {
            config->target = UINT32_MAX;
        } else {
            const uint32_t target = value->nodes[0];
            const struct x3d_route_node *node = &runtime->model->route_nodes[index];
            if (!definition_reference(runtime,target,node->scope)) return SULFUR_STATUS_INVALID_ARGUMENT;
            const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
            const sulfur_scene_node *definition = sulfur_scene_get_definition(asset->native_scene,target);
            if (definition->collision_proxy || !runtime->model->definition_refs[target-runtime->mapping.definition].transform_target) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            config->target = target;
        }
    } else if (strcmp(name,"enabled") == 0) {
        const bool enabled = v[0] != 0;
        if (config->kind == SENSOR_COLLISION) {
            const sulfur_status status = sulfur_scene_instance_set_collision_enabled(runtime->instance,
                runtime->model->route_nodes[index].definition,enabled);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        config->enabled = sensor->info.enabled = enabled;
        if (is_keyboard_sensor(config->kind) && enabled) {
            if (runtime->keyboard != UINT32_MAX && runtime->keyboard != index) {
                const uint32_t previous = runtime->keyboard;
                struct x3d_runtime_sensor *other = runtime->nodes[previous].interactive;
                other->config.enabled = other->info.enabled = false;
                sulfur_status status = clear_keyboard_sensor(runtime,previous,time);
                if (status == SULFUR_STATUS_SUCCESS) status = sensor_number(runtime,previous,"enabled",time,0);
                if (status != SULFUR_STATUS_SUCCESS) return status;
            }
            runtime->keyboard = index;
        } else if (is_keyboard_sensor(config->kind) && runtime->keyboard == index) {
            runtime->keyboard = UINT32_MAX;
            return clear_keyboard_sensor(runtime,index,time);
        } else if (!enabled && is_pointing_sensor(config->kind)) {
            sulfur_scene_drag_end(&sensor->drag);
            sulfur_status status = sensor_active(runtime,index,time,false);
            if (status == SULFUR_STATUS_SUCCESS) status = sensor_over(runtime,index,time,false);
            return status;
        } else if (!enabled && !is_region_sensor(config->kind)) {
            return sensor_active(runtime,index,time,false);
        }
    } else if (strcmp(name,"description") == 0) {
        if (value->text == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
        copy_sensor_text(sensor->info.description,sizeof(sensor->info.description),value->text);
    } else if (strcmp(name,"autoOffset") == 0) config->auto_offset = v[0] != 0;
    else if (strcmp(name,"deletionAllowed") == 0) config->deletion_allowed = v[0] != 0;
    else if (strcmp(name,"center") == 0) config->center = vector;
    else if (strcmp(name,"size") == 0) {
        if (v[0] < 0 || v[1] < 0 || v[2] < 0) return SULFUR_STATUS_INVALID_RANGE;
        config->size = vector;
    } else if (strcmp(name,"minPosition") == 0) config->minimum = (sulfur_vec2d){v[0],v[1]};
    else if (strcmp(name,"maxPosition") == 0) config->maximum = (sulfur_vec2d){v[0],v[1]};
    else if (strcmp(name,"minAngle") == 0) config->minimum_angle = v[0]*unit;
    else if (strcmp(name,"maxAngle") == 0) config->maximum_angle = v[0]*unit;
    else if (strcmp(name,"diskAngle") == 0) {
        if (v[0]*unit < 0 || v[0]*unit > .5*acos(-1.0)+1e-7) return SULFUR_STATUS_INVALID_RANGE;
        config->disk_angle = v[0]*unit;
    } else if (strcmp(name,"offset") == 0 && config->kind == SENSOR_PLANE) config->offset = vector;
    else if (strcmp(name,"offset") == 0 && config->kind == SENSOR_CYLINDER) config->angle = v[0]*unit;
    else {
        sulfur_quatd *rotation = strcmp(name,"axisRotation") == 0 ? &config->axis : &config->orientation;
        if (v[3] == 0) *rotation = (sulfur_quatd){0,0,0,1};
        else return sulfur_quatd_from_axis_angle(vector,v[3]*unit,rotation);
    }
    return SULFUR_STATUS_SUCCESS;
}

static void cancel_inline_job(struct x3d_runtime_inline *inline_state)
{
    if (inline_state->job != NULL) {
        sulfur_x3d_inline_job_cancel(inline_state->job);
        sulfur_x3d_inline_job_destroy(inline_state->job);
        inline_state->job = NULL;
    }
}

static void release_inline_budget(struct x3d_inline_budget *budget)
{
    if (budget != NULL && atomic_fetch_sub_explicit(&budget->references,1,memory_order_acq_rel) == 1) {
        sulfur_asset_transfer_budget_destroy(budget->transfer);
        free(budget);
    }
}

static bool reserve_inline_bytes(atomic_size_t *used, size_t bytes, size_t limit)
{
    size_t current = atomic_load_explicit(used,memory_order_relaxed);
    do {
        if (current > limit || bytes > limit-current) return false;
    } while (!atomic_compare_exchange_weak_explicit(used,&current,current+bytes,memory_order_relaxed,memory_order_relaxed));
    return true;
}

static void release_replacement_image(void *owner)
{
    struct x3d_replacement_image *image = owner;
    if (image == NULL) return;
    sulfur_image_destroy(image->image);
    atomic_fetch_sub_explicit(&image->budget->image_bytes,image->bytes,memory_order_relaxed);
    release_inline_budget(image->budget);
    free(image);
}

static void cancel_texture_job(struct x3d_runtime_node *state)
{
    sulfur_x3d_inline_job_cancel(state->texture_job);
    sulfur_x3d_inline_job_destroy(state->texture_job);
    state->texture_job = NULL;
    state->texture_job_ready = false;
}

static sulfur_status update_image_url(sulfur_x3d_runtime *runtime,uint32_t index,const struct x3d_event_value *value)
{
    if (value->count > X3D_URL_COUNT || value->bytes > X3D_URL_BYTES) return SULFUR_STATUS_INVALID_RANGE;
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    struct x3d_runtime_node *state = &runtime->nodes[index];
    struct conversion conversion = {.document = node->document};
    const sulfur_x3d_node *source = sulfur_x3d_get_node(node->document,node->document_node);
    if (node->target_count == 0 || !document_boolean(&conversion,source,"load")) return SULFUR_STATUS_SUCCESS;
    if (value->count == 0) {
        const sulfur_status status = sulfur_scene_instance_set_definition_texture_image(runtime->instance,node->targets,
            node->target_count,&node->binding->image_binding,(sulfur_scene_texture_image){0},NULL,NULL);
        if (status == SULFUR_STATUS_SUCCESS) cancel_texture_job(state);
        return status;
    }

    const sulfur_x3d_inline_job *pending = state->texture_job;
    if (pending != NULL && pending->url_bytes == value->bytes &&
        memcmp(pending->urls,value->strings,value->bytes) == 0) return SULFUR_STATUS_SUCCESS;
    struct x3d_inline_budget *budget = runtime->root->inline_budget;
    const char *base = x3d_document_url_source(node->document,node->document_node,"url",NULL);
    const size_t base_bytes = base != NULL ? strlen(base)+1 : 1;
    const size_t bytes = sizeof(sulfur_x3d_inline_job)+value->bytes+base_bytes;
    if (!reserve_inline_bytes(&budget->image_bytes,bytes,budget->max_image_bytes)) return SULFUR_STATUS_INVALID_RANGE;
    sulfur_x3d_inline_job *job = calloc(1,sizeof(*job));
    if (job == NULL) {
        atomic_fetch_sub_explicit(&budget->image_bytes,bytes,memory_order_relaxed);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    atomic_init(&job->references,1);
    atomic_init(&job->cancelled,false);
    job->budget = budget;
    atomic_fetch_add_explicit(&budget->references,1,memory_order_relaxed);
    job->image_work_bytes = bytes;
    job->base = strdup(base != NULL ? base : "");
    job->urls = malloc(value->bytes);
    if (job->base == NULL || job->urls == NULL) {
        sulfur_x3d_inline_job_destroy(job);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(job->urls,value->strings,value->bytes);
    job->count = value->count;
    job->url_bytes = value->bytes;
    job->index = index;
    job->scope_base = runtime->scope_base;
    job->texture = true;
    cancel_texture_job(state);
    state->texture_job = job;
    state->texture_job_ready = true;
    return SULFUR_STATUS_SUCCESS;
}

static void cancel_script_job(struct x3d_runtime_node *state)
{
    sulfur_x3d_inline_job_cancel(state->script_job);
    sulfur_x3d_inline_job_destroy(state->script_job);
    state->script_job = NULL;
    state->script_job_ready = false;
}

static sulfur_status defer_script_url(sulfur_x3d_runtime *runtime,struct x3d_runtime_node *state,
    const struct x3d_event_value *value)
{
    sulfur_x3d_runtime *root = runtime->root;
    if (value->bytes > MAX_SCRIPT_BYTES-root->script_replacement_bytes+state->script_url_bytes)
        return SULFUR_STATUS_INVALID_RANGE;
    char *urls = value->bytes != 0 ? malloc(value->bytes) : NULL;
    if (value->bytes != 0 && urls == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    if (urls != NULL) memcpy(urls,value->strings,value->bytes);
    free(state->script_urls);
    root->script_replacement_bytes = root->script_replacement_bytes-state->script_url_bytes+value->bytes;
    state->script_urls = urls;
    state->script_url_count = value->count;
    state->script_url_bytes = value->bytes;
    state->script_deferred_url = true;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status update_script_url(sulfur_x3d_runtime *runtime,uint32_t index,double time,
    const struct x3d_event_value *value)
{
    if (value->count > X3D_URL_COUNT || value->bytes > X3D_URL_BYTES) return SULFUR_STATUS_INVALID_RANGE;
    if (runtime->root->script_config.worker_path == NULL || runtime->root->shutting_down_scripts)
        return SULFUR_STATUS_SUCCESS;
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    struct x3d_runtime_node *state = &runtime->nodes[index];
    if (!state->script_loading_enabled) return defer_script_url(runtime,state,value);
    struct x3d_inline_budget *budget = runtime->root->inline_budget;
    sulfur_x3d_inline_job *job = NULL;
    if (value->count != 0) {
        const bool replace_untaken_job = state->script_job_ready;
        if (!replace_untaken_job &&
            atomic_load_explicit(&budget->script_jobs,memory_order_relaxed) >= runtime->root->script_worker_limit)
            return SULFUR_STATUS_RESOURCE_BUSY;
        job = calloc(1,sizeof(*job));
        if (job == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        atomic_init(&job->references,1);
        atomic_init(&job->cancelled,false);
        const char *base = x3d_document_node_source(node->script_document,node->document_node);
        job->base = strdup(base != NULL ? base : "");
        job->urls = malloc(value->bytes);
        if (job->base == NULL || job->urls == NULL) {
            sulfur_x3d_inline_job_destroy(job);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        memcpy(job->urls,value->strings,value->bytes);
        job->count = value->count;
        job->url_bytes = value->bytes;
        job->index = index;
        job->scope_base = runtime->scope_base;
        job->script = true;
        cancel_script_job(state);
        job->budget = budget;
        atomic_fetch_add_explicit(&budget->references,1,memory_order_relaxed);
        atomic_fetch_add_explicit(&budget->script_jobs,1,memory_order_relaxed);
    }
    cancel_script_job(state);
    release_script_sources(state->script_next);
    state->script_next = NULL;
    runtime->root->script_replacement_bytes -= state->script_next_bytes;
    state->script_next_bytes = 0;
    state->script_reload_ready = job == NULL;
    if (job == NULL) {
        free(state->script_urls);
        state->script_urls = NULL;
        state->script_url_count = 0;
        runtime->root->script_replacement_bytes -= state->script_url_bytes;
        state->script_url_bytes = 0;
    }
    state->script_job = job;
    state->script_job_ready = job != NULL;
    state->script_deferred_url = false;
    x3d_script_shutdown(state->script,time);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status update_script_load(sulfur_x3d_runtime *runtime,uint32_t index,double time,bool enabled)
{
    struct x3d_runtime_node *state = &runtime->nodes[index];
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    if (state->script_loading_enabled == enabled) return SULFUR_STATUS_SUCCESS;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (!enabled) {
        const sulfur_x3d_inline_job *job = state->script_job;
        if (job != NULL) status = defer_script_url(runtime,state,&(const struct x3d_event_value){
            .strings = job->urls,.count = job->count,.bytes = job->url_bytes});
        if (status != SULFUR_STATUS_SUCCESS) return status;
        cancel_script_job(state);
        x3d_script_shutdown(state->script,time);
        state->script_started = false;
        state->script_loading_enabled = false;
        return SULFUR_STATUS_SUCCESS;
    }
    state->script_loading_enabled = true;
    if (state->script_deferred_url) {
        status = update_script_url(runtime,index,time,&(const struct x3d_event_value){
            .strings = state->script_urls,.count = state->script_url_count,.bytes = state->script_url_bytes});
    } else if (!node->script_load && node->script_source == NULL && !state->script_replaced) {
        const sulfur_x3d_field *urls = sulfur_x3d_find_field(node->document,node->document_node,"url");
        if (urls != NULL && urls->count != 0) {
            char packed[X3D_URL_BYTES];
            size_t bytes = 0;
            if (urls->count > X3D_URL_COUNT) status = SULFUR_STATUS_INVALID_RANGE;
            for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < urls->count; ++i) {
                size_t length = strnlen(urls->value.strings[i],sizeof(packed)-bytes);
                if (length == sizeof(packed)-bytes) status = SULFUR_STATUS_INVALID_RANGE;
                else {
                    memcpy(packed+bytes,urls->value.strings[i],length+1);
                    bytes += length+1;
                }
            }
            if (status == SULFUR_STATUS_SUCCESS)
                status = update_script_url(runtime,index,time,&(const struct x3d_event_value){
                    .strings = packed,.count = urls->count,.bytes = bytes});
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) state->script_loading_enabled = false;
    return status;
}

static void retire_inline_runtime(struct x3d_runtime_inline *state,double time)
{
    if (state->mounted == NULL) return;
    shutdown_scripts(state->mounted,time,true);
    if (sulfur_x3d_runtime_scripts_pending(state->mounted)) state->retiring = state->mounted;
    else sulfur_x3d_runtime_destroy(state->mounted);
    state->mounted = NULL;
}

static sulfur_status update_inline_input(sulfur_x3d_runtime *runtime,uint32_t index,const char *field,double time,
    const struct x3d_event_value *value,bool *accepted)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    struct x3d_runtime_inline *state = runtime->nodes[index].inline_state;
    if (state == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (strcmp(field,"autoRefresh") == 0 || strcmp(field,"autoRefreshTimeLimit") == 0) {
        const double interval = value->scalar[0];
        if (interval < 0) return SULFUR_STATUS_INVALID_RANGE;
        if (strcmp(field,"autoRefresh") == 0) {
            state->interval = interval;
            state->deadline = interval > 0 && state->loaded ? time+interval : INFINITY;
        } else state->limit = interval;
        return SULFUR_STATUS_SUCCESS;
    }
    const bool url = strcmp(field,"url") == 0;
    const bool load = url ? state->load : value->scalar[0] != 0;
    if (!url && load == state->load && (state->loaded || state->pending || state->job != NULL || !load)) {
        *accepted = false;
        return SULFUR_STATUS_SUCCESS;
    }
    char *copy = NULL;
    if (url && value->bytes != 0) {
        if (value->count > X3D_URL_COUNT || value->bytes > X3D_URL_BYTES) return SULFUR_STATUS_INVALID_RANGE;
        copy = malloc(value->bytes);
        if (copy == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        memcpy(copy,value->strings,value->bytes);
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if ((url || !load) && state->loaded) {
        status = sulfur_scene_instance_set_definition_children(runtime->instance,node->definition,NULL,0);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        free(copy);
        return status;
    }
    cancel_inline_job(state);
    retire_inline_runtime(state,time);
    if (url) {
        free(state->urls);
        state->urls = copy;
        state->url_count = value->count;
        state->bytes = value->bytes;
    }
    state->load = load;
    state->loaded = false;
    state->pending = load && state->url_count != 0;
    state->deadline = INFINITY;
    state->started = time;
    state->preferred = 0;
    state->status = SULFUR_STATUS_SUCCESS;
    return refresh_import_routes(runtime->root);
}

static sulfur_status receive_prototype_output(const sulfur_event_delivery *delivery,void *owner)
{
    const struct x3d_runtime_field *field = owner;
    const sulfur_x3d_runtime *runtime = field->runtime;
    const uint32_t node = runtime->model->route_fields[field->index].node;
    if (field->output == 0 || !active_scope(runtime,runtime->model->route_nodes[node].scope)) return SULFUR_STATUS_SUCCESS;
    return sulfur_event_publish(runtime->events,field->output,delivery->timestamp,delivery->payload);
}

static sulfur_status update_displacer(sulfur_x3d_runtime *runtime,uint32_t index,const char *field,const double *values,size_t count)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    struct x3d_runtime_node *state = &runtime->nodes[index];
    if (strcmp(field,"weight") == 0) {
        if (fabs(values[0]) > FLT_MAX) return SULFUR_STATUS_INVALID_RANGE;
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        for (uint32_t i = 0; i < node->target_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            status = sulfur_scene_instance_set_definition_morph(runtime->instance,node->targets[i],node->morph_channels[i],(float)values[0]);
        }
        return status;
    }
    const bool coordinates = strcmp(field,"coordIndex") == 0;
    const int32_t *old_indices = state->displacer_indices != NULL ? state->displacer_indices : node->displacer_indices;
    const double *old_deltas = state->displacements != NULL ? state->displacements : node->displacements;
    const size_t index_count = coordinates ? count : state->displacer_indices != NULL ? state->displacer_index_count : node->displacer_index_count;
    const size_t delta_count = !coordinates ? count/3 : state->displacements != NULL ? state->displacement_count : node->displacement_count;
    if (index_count > X3D_GEOMETRY_ITEMS || delta_count > X3D_GEOMETRY_ITEMS) return SULFUR_STATUS_INVALID_RANGE;
    int32_t *indices = coordinates ? malloc((count == 0 ? 1 : count)*sizeof(*indices)) : NULL;
    double *deltas = !coordinates ? malloc((count == 0 ? 1 : count)*sizeof(*deltas)) : NULL;
    if ((coordinates && indices == NULL) || (!coordinates && deltas == NULL)) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0; coordinates && i < count; ++i) {
        if (values[i] < 0 || values[i] > INT32_MAX || trunc(values[i]) != values[i]) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        indices[i] = (int32_t)values[i];
    }
    if (!coordinates && count != 0) memcpy(deltas,values,count*sizeof(*deltas));
    const int32_t *selected = coordinates ? indices : old_indices;
    const double *offsets = coordinates ? old_deltas : deltas;
    sulfur_scene_morph_position_update *updates = node->target_count != 0 ? calloc(node->target_count,sizeof(*updates)) : NULL;
    if (node->target_count != 0 && updates == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    size_t scratch = 0;
    for (uint32_t j = 0; j < node->target_count && status == SULFUR_STATUS_SUCCESS; ++j) {
        const struct x3d_deformation *deform = node->target_deformations[j];
        sulfur_mesh_mappings map;
        status = sulfur_mesh_get_mappings(deform->source_mesh->explicit_mesh,&map);
        if (status != SULFUR_STATUS_SUCCESS) break;
        const size_t bytes = (size_t)map.vertex_count*sizeof(sulfur_vec3f);
        if (bytes > (64U<<20)-scratch) {
            status = SULFUR_STATUS_INVALID_RANGE;
            break;
        }
        scratch += bytes;
        sulfur_vec3f *points = calloc(deform->source_points,sizeof(*points));
        sulfur_vec3f *positions = calloc(map.vertex_count,sizeof(*positions));
        if (points == NULL || positions == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_mesh_map_sparse_offsets(&map,deform->source_points,selected,index_count,
                offsets,delta_count,deform->morph_to_geometry,points,positions);
        }
        free(points);
        updates[j] = (sulfur_scene_morph_position_update){node->targets[j],node->morph_channels[j],0,map.vertex_count,positions};
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_set_morph_positions(runtime->instance,updates,node->target_count);
    for (uint32_t i = 0; updates != NULL && i < node->target_count; ++i) free((void *)updates[i].positions);
    free(updates);
    if (status == SULFUR_STATUS_SUCCESS) {
        if (coordinates) {
            free(state->displacer_indices);
            state->displacer_indices = indices;
            state->displacer_index_count = count;
        } else {
            free(state->displacements);
            state->displacements = deltas;
            state->displacement_count = count/3;
        }
    } else {
        free(indices);
        free(deltas);
    }
    return status;
}

static const struct x3d_motion *runtime_motion(const sulfur_x3d_runtime *runtime,uint32_t node)
{
    return runtime->nodes[node].edited_motion != NULL ? runtime->nodes[node].edited_motion : runtime->model->route_nodes[node].motion;
}

static uint32_t clamp_motion_frame(int32_t frame,uint32_t count)
{
    return frame < 0 || count == 0 ? 0 : (uint32_t)frame < count ? (uint32_t)frame : count-1;
}

static sulfur_status motion_output(sulfur_x3d_runtime *runtime,uint32_t node,const char *field,double time,double value)
{
    return emit_route_field(runtime,node,field,time,&(const struct x3d_event_value){.count = 1,.scalar = {value}});
}

static sulfur_status apply_motion_frame(sulfur_x3d_runtime *runtime,const struct x3d_motion_association *association,
    const struct x3d_motion *motion,uint32_t frame,double time)
{
    const sulfur_animation_frames frames = {motion->values,motion->frame_count,motion->channel_count};
    const double *values = sulfur_animation_frame_values(frames,frame);
    if (values == NULL) return SULFUR_STATUS_SUCCESS;
    for (uint32_t g = 0; g < motion->group_count; ++g) {
        const struct x3d_motion_group *group = &motion->groups[g];
        const uint32_t joint = motion_joint(association,group->name);
        if (joint == UINT32_MAX) continue;
        const struct x3d_runtime_node *state = &runtime->nodes[joint];
        sulfur_spatial_transform transform = state->transform;
        bool changed;
        sulfur_status status = sulfur_animation_frame_transform(frames,frame,group->first,group->channels,group->count,
            motion->enabled_channels,motion->enabled_count,360.0,state->rotation_baseline,&transform,&changed);
        if (status == SULFUR_STATUS_SUCCESS && changed) status = apply_route_transform(runtime,joint,transform);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    return motion_output(runtime,association->motion_node,"frameIndex",time,frame);
}

static void initialize_motion_state(struct x3d_motion_state *state,const struct x3d_motion *motion,bool associated)
{
    *state = (struct x3d_motion_state){.enabled = motion->enabled,.associated = associated,
        .player = {.loop = motion->loop,
            .first = clamp_motion_frame(motion->start,motion->frame_count),.last = clamp_motion_frame(motion->end,motion->frame_count),
            .increment = motion->increment,.duration = motion->duration,.deadline = INFINITY}};
    state->player.frame = motion->authored_frame ? clamp_motion_frame(motion->frame,motion->frame_count) :
        state->player.increment < 0 && state->player.first <= state->player.last ? state->player.last : state->player.first;
}

static sulfur_status update_motion(sulfur_x3d_runtime *runtime,uint32_t node,const char *field,double time,
    const struct x3d_event_value *payload)
{
    const double *values = payload->values != NULL ? payload->values : payload->scalar;
    const struct x3d_motion *motion = runtime_motion(runtime,node);
    const bool mask = strcmp(field,"channelsEnabled") == 0;
    const bool frame_data = strcmp(field,"values") == 0;
    const bool joints = strcmp(field,"joints") == 0;
    const bool channels = strcmp(field,"channels") == 0;
    const bool name = strcmp(field,"name") == 0;
    if ((joints || channels || name || strcmp(field,"description") == 0) && payload->text == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (strcmp(field,"loa") == 0) {
        if (values[0] < -1 || values[0] > 4) return SULFUR_STATUS_INVALID_RANGE;
        runtime->nodes[node].motion_loa = (int32_t)values[0];
        runtime->nodes[node].has_motion_loa = true;
        return SULFUR_STATUS_SUCCESS;
    }
    if (strcmp(field,"description") == 0) {
        char *edited = strdup(payload->text);
        if (edited == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        free(runtime->nodes[node].motion_description);
        runtime->nodes[node].motion_description = edited;
        return SULFUR_STATUS_SUCCESS;
    }
    if (mask || frame_data || joints || channels || name) {
        const uint32_t old_frames = motion->frame_count;
        struct x3d_motion *edited = calloc(1,sizeof(*edited));
        if (edited == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        *edited = *motion;
        edited->groups = NULL;
        edited->group_count = edited->channel_count = 0;
        edited->enabled_channels = NULL;
        edited->values = NULL;
        edited->name = strdup(name ? payload->text : motion->name);
        edited->description = strdup(motion->description);
        edited->joints = strdup(joints ? payload->text : motion->joints);
        edited->channels = strdup(channels ? payload->text : motion->channels);
        sulfur_status status = edited->name != NULL && edited->description != NULL && edited->joints != NULL && edited->channels != NULL ?
            motion_layout(edited) : SULFUR_STATUS_ALLOCATION_FAILED;
        const size_t length = frame_data ? payload->count : (size_t)old_frames*motion->channel_count;
        const double *data = frame_data ? values : motion->values;
        if (status == SULFUR_STATUS_SUCCESS) status = motion_frame_data(edited,data,length);
        struct x3d_motion *previous = runtime->nodes[node].edited_motion;
        const size_t prior_bytes = previous != NULL ? previous->bytes : 0;
        const size_t flags = mask ? payload->count : motion->enabled_count;
        if (status == SULFUR_STATUS_SUCCESS) {
            edited->enabled_count = (uint32_t)(flags < edited->channel_count ? flags : edited->channel_count);
            edited->bytes += length*sizeof(*edited->values)+edited->enabled_count*sizeof(*edited->enabled_channels);
            if (edited->bytes > X3D_INTERPOLATOR_BYTES-runtime->root->motion_edit_bytes+prior_bytes) {
                status = SULFUR_STATUS_INVALID_RANGE;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && (channels || joints)) {
            for (uint32_t i = 0; i < runtime->model->motion_count && status == SULFUR_STATUS_SUCCESS; ++i) {
                const struct x3d_motion_association *entry = &runtime->model->motions[i];
                if (entry->motion_node != node) continue;
                for (uint32_t g = 0; g < edited->group_count; ++g) {
                    const char *joint = edited->groups[g].name;
                    if (strcmp(joint,"IGNORED") != 0 && motion_joint(entry,joint) == UINT32_MAX) {
                        status = SULFUR_STATUS_INVALID_ARGUMENT;
                        break;
                    }
                }
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && length != 0) {
            edited->values = malloc(length*sizeof(*edited->values));
            if (edited->values == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
            else memcpy(edited->values,data,length*sizeof(*edited->values));
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            if (edited->enabled_count != 0) {
                edited->enabled_channels = malloc(edited->enabled_count*sizeof(*edited->enabled_channels));
                if (edited->enabled_channels == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
                else for (uint32_t i = 0; i < edited->enabled_count; ++i) {
                    edited->enabled_channels[i] = mask ? values[i] != 0 : motion->enabled_channels[i];
                }
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            release_motion(edited);
            return status;
        }
        release_motion(previous);
        runtime->root->motion_edit_bytes = runtime->root->motion_edit_bytes-prior_bytes+edited->bytes;
        runtime->nodes[node].edited_motion = edited;
        motion = edited;
        if (old_frames != motion->frame_count) {
            status = motion_output(runtime,node,"frameCount",time,motion->frame_count);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            for (uint32_t i = 0; i < runtime->model->motion_count; ++i) {
                if (runtime->model->motions[i].motion_node != node) continue;
                struct x3d_motion_state *state = &runtime->motions[i];
                state->player.last = motion->frame_count != 0 ? motion->frame_count-1 : 0;
                state->player.first = clamp_motion_frame((int32_t)state->player.first,motion->frame_count);
                state->player.frame = clamp_motion_frame((int32_t)state->player.frame,motion->frame_count);
            }
        }
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < runtime->model->motion_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const struct x3d_motion_association *association = &runtime->model->motions[i];
        if (association->motion_node != node) continue;
        struct x3d_motion_state *state = &runtime->motions[i];
        bool sample = mask || frame_data || joints || channels;
        if (strcmp(field,"enabled") == 0) {
            if (state->enabled != (values[0] != 0)) {
                state->enabled = values[0] != 0;
                state->player.running = false;
                state->player.deadline = INFINITY;
            }
        } else if (strcmp(field,"loop") == 0) {
            state->player.loop = values[0] != 0;
        } else if (strcmp(field,"frameDuration") == 0) {
            if (!(values[0] > 0 && isfinite(values[0]))) return SULFUR_STATUS_INVALID_RANGE;
            state->player.duration = values[0];
            if (state->player.increment != 0) sulfur_animation_frame_player_reschedule(&state->player,time);
        } else if (strcmp(field,"frameIncrement") == 0) {
            state->player.increment = (int32_t)values[0];
            sulfur_animation_frame_player_reschedule(&state->player,time);
        } else if (strcmp(field,"startFrame") == 0) {
            state->player.first = clamp_motion_frame((int32_t)values[0],motion->frame_count);
        } else if (strcmp(field,"endFrame") == 0) {
            state->player.last = clamp_motion_frame((int32_t)values[0],motion->frame_count);
        } else if (strcmp(field,"frameIndex") == 0) {
            if (motion->frame_count == 0) {
                state->player.frame = 0;
                state->player.seek_pending = false;
            } else {
                sample = sulfur_animation_frame_player_seek(&state->player,
                    clamp_motion_frame((int32_t)values[0],motion->frame_count),motion->frame_count);
            }
        } else if ((strcmp(field,"next") == 0 || strcmp(field,"previous") == 0) && values[0] != 0) {
            const int32_t step = strcmp(field,"next") == 0 ? 1 : -1;
            state->player.seek_pending = false;
            state->player.frame = sulfur_animation_frame_advance(state->player.frame,state->player.first,state->player.last,
                state->player.first <= state->player.last ? step : -step,true,NULL);
            sample = true;
        }
        if (sample && association->joint_count != 0) status = apply_motion_frame(runtime,association,motion,state->player.frame,time);
    }
    return status;
}

static sulfur_status advance_motion_frames(sulfur_x3d_runtime *runtime,double time)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < runtime->model->motion_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const struct x3d_motion_association *association = &runtime->model->motions[i];
        struct x3d_motion_state *state = &runtime->motions[i];
        const uint32_t node = association->motion_node;
        const struct x3d_motion *motion = runtime_motion(runtime,node);
        if (!state->enabled || !state->associated || !active_scope(runtime,runtime->model->route_nodes[node].scope) ||
            motion->frame_count == 0) continue;
        const sulfur_animation_frame_event event = sulfur_animation_frame_player_step(&state->player,motion->frame_count,time);
        if (event == SULFUR_ANIMATION_FRAME_IDLE) continue;
        if (event == SULFUR_ANIMATION_FRAME_STARTED) status = motion_output(runtime,node,"frameCount",time,motion->frame_count);
        if (status == SULFUR_STATUS_SUCCESS && (event == SULFUR_ANIMATION_FRAME_STARTED || event == SULFUR_ANIMATION_FRAME_LOOPED))
            status = motion_output(runtime,node,"cycleTime",time,time);
        if (status == SULFUR_STATUS_SUCCESS) status = apply_motion_frame(runtime,association,motion,state->player.frame,time);
        if (status == SULFUR_STATUS_SUCCESS) status = motion_output(runtime,node,"elapsedTime",time,state->player.elapsed);
    }
    for (uint32_t i = 0; i < runtime->inline_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_x3d_runtime *child = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (child != NULL) status = advance_motion_frames(child,time);
    }
    return status;
}

static sulfur_status update_audio_stream(sulfur_x3d_runtime *runtime,uint32_t node,const struct x3d_event_value *value)
{
    uint32_t definition = runtime->model->route_nodes[node].definition;
    const uint32_t clip = runtime_clip(runtime,definition);
    const uint32_t group = runtime_sound(runtime,definition);
    if (value->count > X3D_URL_COUNT || value->bytes > X3D_URL_BYTES) return SULFUR_STATUS_INVALID_RANGE;
    struct x3d_stream_identifiers *current;
    const struct x3d_stream_identifiers *authored;
    if (group != UINT32_MAX && runtime->sounds[group].stream_destination) {
        current = &runtime->sounds[group].identifiers;
        authored = &runtime->model->sounds[group].identifiers;
    } else if (clip != UINT32_MAX && runtime->model->audio_clips[clip].kind == AUDIO_STREAM) {
        current = &runtime->clips[clip].identifiers;
        authored = &runtime->model->audio_clips[clip].identifiers;
    } else return SULFUR_STATUS_UNSUPPORTED;
    struct x3d_stream_identifiers next = {0};
    if (value->count != 0) {
        next.values = calloc(value->count,sizeof(*next.values));
        if (next.values == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const char *string = value->strings;
    for (; next.count < value->count; ++next.count) {
        next.values[next.count] = strdup(string);
        if (next.values[next.count] == NULL) {
            destroy_stream_identifiers(&next);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        string += strlen(string)+1;
    }
    if (current->values != authored->values) destroy_stream_identifiers(current);
    *current = next;
    runtime->voices_prepared = false;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status replace_audio_clip(sulfur_x3d_runtime *runtime,uint32_t node,const char *field,
    const struct x3d_event_value *value)
{
    const struct x3d_route_node *route = &runtime->model->route_nodes[node];
    uint32_t index = runtime_clip(runtime,route->definition);
    if (index == UINT32_MAX || runtime->model->audio_clips[index].kind > AUDIO_BUFFER)
        return SULFUR_STATUS_UNSUPPORTED;
    const struct x3d_audio_clip *authored = &runtime->model->audio_clips[index];
    struct x3d_runtime_clip *playback = &runtime->clips[index];
    struct x3d_audio_clip next = *authored;
    next.resource = NULL;
    next.encoded = NULL;
    next.encoded_size = 0;
    next.duration = -1;
    next.loop_first = next.loop_end = 0;
    size_t used = 0;
    for (uint32_t i = 0; i < runtime->model->audio_clip_count; ++i) {
        if (i != index) used += runtime->clips[i].replacement_bytes;
    }
    const size_t before = used;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (value->count != 0 && strcmp(field,"buffer") == 0) {
        if (authored->kind != AUDIO_BUFFER) return SULFUR_STATUS_UNSUPPORTED;
        const sulfur_x3d_field *channels = sulfur_x3d_find_field(route->document,route->document_node,"numberOfChannels");
        const sulfur_x3d_field *rate = sulfur_x3d_find_field(route->document,route->document_node,"sampleRate");
        sulfur_audio_buffer_view view = {0};
        const struct x3d_audio_clip *current = runtime_audio_clip(runtime,index);
        if (current->resource != NULL) sulfur_audio_resource_get_view(current->resource,&view);
        status = audio_pcm_resource(value->values != NULL ? value->values : value->scalar,value->count,
            channels != NULL ? channels->value.integers[0] : current->resource != NULL ? (int32_t)view.format.channel_count : 1,
            rate != NULL ? rate->value.numbers[0] : current->resource != NULL ? (double)view.format.sample_rate :
                runtime->root->audio != NULL ? runtime->root->audio->config.sample_rate : 48000,&used,&next);
    } else if (value->count != 0) {
        if (value->count > X3D_URL_COUNT || value->bytes > X3D_URL_BYTES) return SULFUR_STATUS_INVALID_RANGE;
        const char *url = value->strings;
        for (size_t i = 0; i < value->count; ++i) {
            sulfur_asset_resource resource = {0};
            sulfur_asset_location location = {0};
            status = x3d_document_resolve_reference(route->document,route->document_node,url,
                X3D_AUDIO_SOURCE_BYTES,&resource,&location);
            if (status == SULFUR_STATUS_SUCCESS) status = decode_audio_clip(NULL,&used,&resource,&next);
            sulfur_asset_resource_release(&resource);
            if (status == SULFUR_STATUS_SUCCESS || status == SULFUR_STATUS_ALLOCATION_FAILED) break;
            url += strlen(url)+1;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (next.duration > 0) {
        if (next.kind == AUDIO_BUFFER)
            audio_buffer_loop(route->document,sulfur_x3d_get_node(route->document,route->document_node),&next);
        const double pitch = fabs(playback->pitch * exp2((next.kind == AUDIO_BUFFER ? playback->detune : 0) / 1200.0));
        if (pitch > 0) {
            bool accepted;
            status = apply_time_input(runtime,node,"cycleInterval",next.duration/pitch,&accepted);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_audio_resource_destroy(next.resource);
        free(next.encoded);
        return status;
    }
    release_voices(runtime);
    sulfur_audio_resource_destroy(playback->replacement.resource);
    free(playback->replacement.encoded);
    playback->replacement = next;
    playback->replacement_bytes = used-before;
    playback->replaced = true;
    runtime->durations_announced = false;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status update_periodic_wave(sulfur_x3d_runtime *runtime,uint32_t node,
    const struct x3d_event_value *value)
{
    uint32_t clip = runtime_clip(runtime,runtime->model->route_nodes[node].definition);
    if (clip == UINT32_MAX || runtime->model->audio_clips[clip].kind != AUDIO_OSCILLATOR)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    uint32_t selected = UINT32_MAX;
    if (value->count != 0) {
        uint32_t definition = value->nodes[0] - runtime->mapping.definition;
        for (uint32_t i = 0; i < runtime->model->audio_clip_count; ++i) {
            if (runtime->model->audio_clips[i].wave_definition == definition) {
                selected = i;
                break;
            }
        }
        if (selected == UINT32_MAX) return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const struct x3d_audio_clip *wave = selected == UINT32_MAX ? &(const struct x3d_audio_clip){
        .waveform = SULFUR_AUDIO_OSCILLATOR_SINE} : &runtime->model->audio_clips[selected];
    for (uint32_t i = 0; i < runtime->voice_count; ++i) {
        struct x3d_runtime_voice *voice = &runtime->voices[i];
        struct x3d_runtime_graph *graph = voice->processing;
        const uint32_t count = graph == NULL ? 1 : graph->count;
        for (uint32_t j = 0; j < count; ++j) {
            struct x3d_runtime_voice *input = graph == NULL ? voice : graph->nodes[j].source;
            if (input == NULL || input->clip != clip || input->oscillator == NULL) continue;
            sulfur_audio_graph_collect(input->graph,NULL);
            sulfur_status status = wave->wave != NULL ? sulfur_audio_node_set_periodic_wave(input->oscillator,wave->wave) :
                sulfur_audio_node_set_oscillator(input->oscillator,wave->waveform);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    runtime->clips[clip].waveform_clip = selected;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status receive_route(const sulfur_event_delivery *delivery,void *owner)
{
    const struct x3d_runtime_field *field = owner;
    sulfur_x3d_runtime *runtime = field->runtime;
    const struct x3d_route_field *definition = &runtime->model->route_fields[field->index];
    const uint32_t index = definition->node;
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    if (runtime->retiring_scripts || !active_scope(runtime,node->scope)) return SULFUR_STATUS_SUCCESS;
    const char *name = definition->definition->name;
    const struct x3d_event_value *payload = delivery->payload;
    const double *values = payload->values != NULL ? payload->values : payload->scalar;
    sulfur_x3d_route_trace *trace = runtime->root->tracing && delivery->connection != 0 ?
        trace_connection(runtime->root,delivery->connection) : NULL;
    if (trace != NULL) {
        ++trace->deliveries;
        trace->timestamp = delivery->timestamp;
        trace->component_count = payload->count;
        memcpy(trace->value,values,(payload->count < 4 ? payload->count : 4)*sizeof(double));
        copy_sensor_text(trace->text,sizeof(trace->text),payload->text);
    }
    bool accepted = true;
    const uint64_t previous_diagnostic = runtime->root->diagnostic_revision;
    sulfur_status status;
    if (node->kind == ROUTE_SCRIPT) {
        if (strcmp(name,"url") == 0 || (node->major >= 4 && strcmp(name,"load") == 0)) {
            status = strcmp(name,"url") == 0 ? update_script_url(runtime,index,delivery->timestamp,payload) :
                update_script_load(runtime,index,delivery->timestamp,values[0] != 0);
            if (status == SULFUR_STATUS_SUCCESS && field->output != 0)
                status = sulfur_event_publish(runtime->events,field->output,delivery->timestamp,payload);
            if (trace != NULL) trace->result = status;
            if (status != SULFUR_STATUS_SUCCESS)
                runtime_diagnostic(runtime,index,SULFUR_X3D_DIAGNOSTIC_RUNTIME_UPDATE,name,NULL,sulfur_status_string(status));
            return status;
        }
        x3d_script *script = runtime->nodes[index].script;
        status = SULFUR_STATUS_SUCCESS;
        if (x3d_script_available(script)) {
            sulfur_embed_value value = {0};
            status = script_input_value(definition->definition->type,payload,runtime->nodes[index].script_access,&value);
            if (status == SULFUR_STATUS_SUCCESS)
                status = runtime->root->script_input_order >= UINT64_MAX-1 ? SULFUR_STATUS_INVALID_RANGE :
                    x3d_script_input(script,name,&value,delivery->timestamp,++runtime->root->script_input_order);
            sulfur_embed_value_release(&value);
            if (status != SULFUR_STATUS_SUCCESS)
                report_script(runtime,index,SULFUR_X3D_DIAGNOSTIC_RUNTIME_UPDATE,name,
                    runtime_script_source(runtime,index)->file,sulfur_status_string(status));
        }
        if (trace != NULL) trace->result = status;
        return SULFUR_STATUS_SUCCESS;
    } else if (node->kind == ROUTE_PROTOTYPE) {
        if (field->prototype_output != 0) {
            status = sulfur_event_publish(runtime->events,field->prototype_output,delivery->timestamp,payload);
            accepted = false;
        } else status = SULFUR_STATUS_SUCCESS;
    } else if (strcmp(name,"streamIdentifier") == 0 && token_in("StreamAudioSource StreamAudioDestination",node->node_type)) {
        status = update_audio_stream(runtime,index,payload);
    } else if (definition->definition->type == SULFUR_X3D_MFNODE) {
        accepted = false;
        status = update_group_children(runtime,index,name,delivery->timestamp,payload);
    } else if (strcmp(name,"set_bind") == 0) {
        status = bind_route_node(runtime,index,values[0] != 0,delivery->timestamp);
    } else {
        switch (node->kind) {
        case ROUTE_IMAGE: status = update_image_url(runtime,index,payload); break;
        case ROUTE_INLINE: status = update_inline_input(runtime,index,name,delivery->timestamp,payload,&accepted); break;
        case ROUTE_SENSOR: status = update_sensor_input(runtime,index,name,delivery->timestamp,payload); break;
        case ROUTE_BOOLEAN_FILTER:
            status = emit_route_field(runtime,index,values[0] != 0 ? "inputTrue" : "inputFalse",delivery->timestamp,payload);
            if (status == SULFUR_STATUS_SUCCESS) status = emit_route_field(runtime,index,"inputNegate",delivery->timestamp,
                &(const struct x3d_event_value){.count = 1,.scalar = {values[0] == 0}});
            break;
        case ROUTE_TIME_TRIGGER:
            status = emit_route_field(runtime,index,"triggerTime",delivery->timestamp,
                &(const struct x3d_event_value){.count = 1,.scalar = {delivery->timestamp}});
            break;
        case ROUTE_BOOLEAN_TRIGGER:
            status = emit_route_field(runtime,index,"triggerTrue",delivery->timestamp,
                &(const struct x3d_event_value){.count = 1,.scalar = {1}});
            break;
        case ROUTE_INTEGER_TRIGGER:
            status = SULFUR_STATUS_SUCCESS;
            if (strcmp(name,"integerKey") == 0) runtime->nodes[index].integer_key = (int32_t)values[0];
            if (strcmp(name,"integerKey") == 0 || values[0] != 0)
                status = emit_route_field(runtime,index,"triggerValue",delivery->timestamp,
                    &(const struct x3d_event_value){.count = 1,.scalar = {runtime->nodes[index].integer_key}});
            break;
        case ROUTE_INTEGER_SEQUENCE:
            status = update_integer_sequence(runtime,index,name,delivery->timestamp,values,payload->count);
            break;
        case ROUTE_TIMER: status = apply_time_input(runtime,index,name,values[0],&accepted); break;
        case ROUTE_AUDIO_CLIP:
            status = strcmp(name,"periodicWave") == 0 ? update_periodic_wave(runtime,index,payload) :
                token_in("buffer url",name) ? replace_audio_clip(runtime,index,name,payload) :
                update_audio_clip(runtime,index,name,values,delivery->timestamp,&accepted);
            break;
        case ROUTE_ACOUSTIC:
            status = update_acoustic_properties(runtime,index,name,values[0],&accepted);
            break;
        case ROUTE_AUDIO_PROCESSOR:
            status = update_audio_processor(runtime,index,name,payload,delivery->timestamp,&accepted);
            break;
        case ROUTE_SOUND: status = update_sound(runtime,index,name,values,delivery->timestamp,&accepted); break;
        case ROUTE_INTERPOLATOR:
            status = strcmp(name,"set_fraction") == 0 ? interpolate_route(runtime,index,delivery->timestamp,values) :
                update_interpolator_route(runtime,index,strcmp(name,"key") == 0,values,payload->count);
            break;
        case ROUTE_TRANSFORM:
            if (strcmp(name,"motionsEnabled") == 0) {
                for (uint32_t i = 0; i < runtime->model->motion_count; ++i) {
                    const struct x3d_motion_association *entry = &runtime->model->motions[i];
                    if (entry->humanoid != index) continue;
                    struct x3d_motion_state *motion = &runtime->motions[i];
                    const bool enabled = entry->slot >= payload->count || values[entry->slot] != 0;
                    if (motion->associated != enabled) {
                        motion->associated = enabled;
                        motion->player.running = false;
                        motion->player.deadline = INFINITY;
                    }
                }
                status = SULFUR_STATUS_SUCCESS;
            } else status = update_route_transform(runtime,index,name,values);
            break;
        case ROUTE_MOTION:
            accepted = strcmp(name,"frameIndex") != 0;
            status = update_motion(runtime,index,name,delivery->timestamp,payload);
            break;
        case ROUTE_DISPLACER: status = update_displacer(runtime,index,name,values,payload->count); break;
        case ROUTE_GROUP:
            status = strcmp(name,"axisOfRotation") == 0 ?
                sulfur_scene_instance_set_billboard_axis(runtime->instance,node->definition,
                    (sulfur_vec3f){(float)values[0],(float)values[1],(float)values[2]}) :
                sulfur_scene_instance_set_definition_visible(runtime->instance,node->definition,values[0] != 0);
            break;
        case ROUTE_MATERIAL: status = update_route_material(runtime,index,name,values); break;
        case ROUTE_LIGHT: status = update_route_light(runtime,index,name,values); break;
        case ROUTE_TEXTURE: status = update_route_texture(runtime,index,name,values); break;
        case ROUTE_VIEW:
            status = strcmp(name,"fieldOfView") == 0 ?
                sulfur_scene_instance_set_definition_camera_fov(runtime->instance,node->definition,
                    (float)(node->angle_unit*values[0])) : update_route_transform(runtime,index,name,values);
            break;
        case ROUTE_SWITCH: status = sulfur_scene_instance_set_switch(runtime->instance,node->definition,(int32_t)values[0]); break;
        case ROUTE_NAVIGATION: case ROUTE_BACKGROUND: case ROUTE_FOG:
            status = update_route_atmosphere(runtime,index,name,payload); break;
        case ROUTE_COORDINATE: case ROUTE_NORMAL: case ROUTE_ELEVATION:
            status = update_route_geometry(runtime,node,values,payload->count); break;
        case ROUTE_INDEX:
            status = update_indexed_geometry(runtime,index,values,payload->count,false); break;
        case ROUTE_TEXT:
            status = update_route_text(runtime,index,payload); break;
        case ROUTE_EXTRUSION:
            status = update_extrusion(runtime,index,name,values,payload->count); break;
        default: status = SULFUR_STATUS_UNSUPPORTED; break;
        }
    }
    if (trace != NULL) trace->result = status;
    if (status != SULFUR_STATUS_SUCCESS && previous_diagnostic == runtime->root->diagnostic_revision)
        runtime_diagnostic(runtime,index,SULFUR_X3D_DIAGNOSTIC_RUNTIME_UPDATE,name,NULL,sulfur_status_string(status));
    if (delivery->connection != 0 && (status == SULFUR_STATUS_INVALID_ARGUMENT ||
        status == SULFUR_STATUS_INVALID_RANGE || status == SULFUR_STATUS_UNSUPPORTED)) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (status == SULFUR_STATUS_SUCCESS && accepted && definition->definition->access == SULFUR_X3D_INPUT_OUTPUT) {
        return emit_route_field(runtime,index,name,delivery->timestamp,payload);
    }
    return status;
}

uint32_t sulfur_x3d_route_count(const sulfur_x3d *model)
{
    return model != NULL ? model->route_count : 0;
}

const sulfur_x3d_route_info *sulfur_x3d_get_route(const sulfur_x3d *model,uint32_t index)
{
    return index < sulfur_x3d_route_count(model) ? &model->routes[index].info : NULL;
}

static void destroy_audio_voice(sulfur_x3d_runtime *runtime,struct x3d_runtime_voice *voice)
{
    if (voice->element != NULL && runtime->root->audio != NULL) {
        const struct x3d_runtime_audio *audio = runtime->root->audio;
        for (size_t i = 0; i < audio->output_count; ++i)
            (void)sulfur_scene_audio_detach(audio->outputs[i].bridge,voice->element);
    }
    sulfur_audio_element_destroy(voice->element);
    sulfur_audio_sound_destroy(voice->sound);
    sulfur_audio_graph_destroy(voice->graph);
    sulfur_audio_decoder_destroy(voice->decoder);
    sulfur_audio_buffer_destroy(voice->block);
    sulfur_audio_buffer_destroy(voice->stream_buffer);
    free(voice->mono);
    if (voice->processing != NULL) {
        runtime->root->audio->delay_bytes -= voice->processing->delay_bytes;
        for (uint32_t i = 0; i < voice->processing->count; ++i) {
            struct x3d_runtime_voice *input = voice->processing->nodes[i].source;
            if (input != NULL) {
                destroy_audio_voice(runtime,input);
                free(input);
            }
        }
        free(voice->processing);
    }
}

static void release_voices(sulfur_x3d_runtime *runtime)
{
    for (uint32_t i = 0; i < runtime->voice_count; ++i) destroy_audio_voice(runtime,&runtime->voices[i]);
    free(runtime->voices);
    runtime->voices = NULL;
    runtime->voice_count = 0;
    runtime->voices_prepared = false;
}

void sulfur_x3d_runtime_destroy(sulfur_x3d_runtime *runtime)
{
    if (runtime != NULL) {
        for (uint32_t i = 0; runtime->nodes != NULL && i < runtime->model->node_count; ++i) {
            struct x3d_runtime_node *state = &runtime->nodes[i];
            destroy_script_state(state);
            cancel_script_job(state);
            release_script_sources(state->script_override);
            release_script_sources(state->script_next);
            free(state->script_urls);
            runtime->root->script_replacement_bytes -= state->script_source_bytes+state->script_next_bytes+state->script_url_bytes;
        }
        if (runtime->root != runtime && runtime->events != NULL && runtime->fields != NULL) {
            for (uint32_t i = 0; i < runtime->model->field_count; ++i) {
                const struct x3d_runtime_field *field = &runtime->fields[i];
                if (field->input != 0) (void)sulfur_event_endpoint_remove(runtime->events,field->input);
                if (field->output != 0) (void)sulfur_event_endpoint_remove(runtime->events,field->output);
                if (field->prototype_input != 0) (void)sulfur_event_endpoint_remove(runtime->events,field->prototype_input);
                if (field->prototype_output != 0) (void)sulfur_event_endpoint_remove(runtime->events,field->prototype_output);
            }
        }
        for (uint32_t i = 0; i < runtime->interactive_count; ++i) {
            struct x3d_runtime_sensor *sensor = runtime->nodes[runtime->interactive_nodes[i]].interactive;
            free(sensor->entered);
            free(sensor);
        }
        for (uint32_t i = 0; i < runtime->inline_count; ++i) {
            struct x3d_runtime_inline *state = runtime->nodes[runtime->inline_nodes[i]].inline_state;
            cancel_inline_job(state);
            sulfur_x3d_runtime_destroy(state->mounted);
            sulfur_x3d_runtime_destroy(state->retiring);
            free(state->urls);
            free(state);
        }
        release_voices(runtime);
        if (runtime->root->pending_anchor.runtime == runtime) runtime->root->pending_anchor.pending = false;
        for (uint32_t i = 0; runtime->sounds != NULL && i < runtime->model->sound_count; ++i) {
            sulfur_audio_resource_destroy(runtime->sounds[i].processor.impulse);
            if (runtime->sounds[i].processor.feedback_inputs != runtime->model->sounds[i].processor.feedback_inputs)
                free(runtime->sounds[i].processor.feedback_inputs);
            if (runtime->sounds[i].identifiers.values != runtime->model->sounds[i].identifiers.values)
                destroy_stream_identifiers(&runtime->sounds[i].identifiers);
        }
        for (uint32_t i = 0; runtime->clips != NULL && i < runtime->model->audio_clip_count; ++i) {
            if (runtime->clips[i].identifiers.values != runtime->model->audio_clips[i].identifiers.values)
                destroy_stream_identifiers(&runtime->clips[i].identifiers);
            sulfur_audio_resource_destroy(runtime->clips[i].replacement.resource);
            free(runtime->clips[i].replacement.encoded);
        }
        free(runtime->sounds);
        free(runtime->clips);
        if (runtime->root == runtime && runtime->audio != NULL) {
            struct x3d_runtime_audio *audio = runtime->audio;
            sulfur_audio_renderer_group_destroy(audio->renderers);
            for (size_t i = 0; i < audio->output_count; ++i) {
                sulfur_scene_audio_destroy(audio->outputs[i].bridge);
                (void)sulfur_audio_renderer_set_output_gain(audio->outputs[i].renderer,1.f);
                if (audio->outputs[i].motion_owned)
                    (void)sulfur_audio_renderer_disable_motion(audio->outputs[i].renderer);
                if (audio->outputs[i].reverb_owned)
                    (void)sulfur_audio_renderer_set_reverb(audio->outputs[i].renderer,NULL);
            }
            sulfur_scene_acoustic_geometry_destroy(runtime->audio->acoustics);
            free(runtime->audio);
        }
        if (runtime->root == runtime) sulfur_event_context_destroy(runtime->events);
        free(runtime->fields);
        free(runtime->inline_nodes);
        free(runtime->sensor_occurrences);
        free(runtime->region_events);
        free(runtime->region_spans);
        free(runtime->interactive_nodes);
        for (uint32_t i = 0; runtime->nodes != NULL && i < runtime->model->node_count; ++i) {
            cancel_texture_job(&runtime->nodes[i]);
            free(runtime->nodes[i].sequence[0]);
            free(runtime->nodes[i].sequence[1]);
            const sulfur_x3d_field *points = &runtime->nodes[i].edited_points;
            const sulfur_x3d_field *indices = &runtime->nodes[i].edited_indices;
            runtime->root->indexed_edit_bytes -= points->count*3*sizeof(double) + indices->count*sizeof(int32_t);
            free((void *)points->value.numbers);
            free((void *)indices->value.integers);
            runtime->root->text_edit_bytes -= runtime->nodes[i].edited_text_bytes;
            free(runtime->nodes[i].edited_text);
            destroy_extrusion(runtime->nodes[i].extrusion);
            free(runtime->nodes[i].displacer_indices);
            free(runtime->nodes[i].displacements);
            struct x3d_motion *edited = runtime->nodes[i].edited_motion;
            if (edited != NULL) runtime->root->motion_edit_bytes -= edited->bytes;
            release_motion(edited);
            free(runtime->nodes[i].motion_description);
        }
        free(runtime->nodes);
        free(runtime->motions);
        free(runtime->trace);
        free(runtime->routes);
        free(runtime->timer_nodes);
        free(runtime->vertices);
        free(runtime->normals);
        if (runtime->interpolation != NULL) release_x3d_interpolation(runtime->interpolation);
        if (runtime->mapped_model != NULL) {
            free(runtime->mapped_model->route_nodes);
            free(runtime->mapped_model);
        }
        free(runtime->mapped_targets);
        release_inline_budget(runtime->inline_budget);
        free(runtime->inline_ancestors);
        if (runtime->root == runtime) {
            free(runtime->runtime_diagnostics);
            free((void *)runtime->script_config.worker_path);
            sulfur_execution_policy_destroy((sulfur_execution_policy *)runtime->script_config.policy);
            free((void *)runtime->script_config.resources);
        }
        if (runtime->account_inline) {
            runtime->root->inline_nodes_retained -= runtime->retained_model->composed_nodes;
            runtime->root->inline_scopes_retained -= runtime->retained_model->route_scope_count;
            for (unsigned i = 0; i < 3; ++i) {
                runtime->root->inline_retained[i] -= runtime->retained_model->retained_bytes[i];
            }
        }
        sulfur_x3d_destroy(runtime->retained_model);
        free(runtime);
    }
}

static sulfur_status create_runtime(const sulfur_x3d *model,sulfur_scene_instance *instance,
    sulfur_x3d_runtime *root,sulfur_scene_subscene_mapping mapping,sulfur_x3d_runtime **out)
{
    if (out == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *out = NULL;
    if (model == NULL || instance == NULL || (root == NULL && sulfur_scene_instance_get_source_asset(instance) != model->asset)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_x3d_runtime *runtime = calloc(1,sizeof(*runtime));
    if (runtime == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    runtime->retained_model = (sulfur_x3d *)model;
    atomic_fetch_add_explicit(&runtime->retained_model->references, 1, memory_order_relaxed);
    runtime->model = model;
    runtime->instance = instance;
    runtime->root = root != NULL ? root : runtime;
    runtime->next_scope = model->route_scope_count;
    runtime->mapping = mapping;
    if (root == NULL) {
        struct x3d_inline_budget *budget = malloc(sizeof(*budget));
        if (budget == NULL) {
            sulfur_x3d_runtime_destroy(runtime);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        atomic_init(&budget->references,1);
        atomic_init(&budget->script_jobs,0);
        atomic_init(&budget->image_bytes,0);
        budget->max_image_bytes = model->composition_limits.max_image_bytes;
        budget->max_requests = model->composition_limits.max_requests;
        budget->max_transfer = model->composition_limits.max_transfer_bytes;
        const sulfur_status transfer_status = sulfur_asset_transfer_budget_create(
            (sulfur_asset_transfer_usage){budget->max_requests,budget->max_transfer},
            (sulfur_asset_transfer_usage){model->requests,model->transferred},&budget->transfer);
        if (transfer_status != SULFUR_STATUS_SUCCESS) {
            free(budget);
            sulfur_x3d_runtime_destroy(runtime);
            return transfer_status;
        }
        runtime->inline_budget = budget;
        runtime->inline_nodes_retained = model->composed_nodes;
        runtime->inline_scopes_retained = model->route_scope_count;
    }
    if (root != NULL) {
        size_t total_targets = 0;
        for (uint32_t i = 0; i < model->node_count; ++i) total_targets += model->route_nodes[i].target_count;
        sulfur_x3d *mapped = malloc(sizeof(*mapped));
        struct x3d_route_node *nodes = model->node_count != 0 ? malloc(model->node_count*sizeof(*nodes)) : NULL;
        uint32_t *targets = total_targets != 0 ? malloc(total_targets*sizeof(*targets)) : NULL;
        if (mapped == NULL || (model->node_count != 0 && nodes == NULL) || (total_targets != 0 && targets == NULL)) {
            free(mapped);
            free(nodes);
            free(targets);
            sulfur_x3d_runtime_destroy(runtime);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        *mapped = *model;
        mapped->route_nodes = nodes;
        runtime->model = runtime->mapped_model = mapped;
        runtime->mapped_targets = targets;
        runtime->scope_base = root->next_scope;
        for (uint32_t i = 0; i < model->node_count; ++i) {
            nodes[i] = model->route_nodes[i];
            if (nodes[i].definition != UINT32_MAX) nodes[i].definition += mapping.definition;
            if (nodes[i].generated_mesh_index != UINT32_MAX) nodes[i].generated_mesh_index += mapping.mesh;
            if (nodes[i].target_count == 0) continue;
            nodes[i].targets = targets;
            for (uint32_t j = 0; j < nodes[i].target_count; ++j) *targets++ = model->route_nodes[i].targets[j]+mapping.definition;
        }
        if (model->interpolator_count != 0) {
            runtime->interpolation = calloc(1,sizeof(*runtime->interpolation)+
                model->interpolator_count*sizeof(*runtime->interpolation->states));
            if (runtime->interpolation == NULL) {
                sulfur_x3d_runtime_destroy(runtime);
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            runtime->interpolation->count = model->interpolator_count;
        }
        model = mapped;
    }
    memcpy(runtime->inline_retained,model->retained_bytes,sizeof(runtime->inline_retained));
    runtime->keyboard = UINT32_MAX;
    runtime->structure_revision = sulfur_scene_instance_structure_revision(instance);
    const sulfur_event_config config = {.queue_capacity = 2*X3D_ROUTE_LIMIT,.endpoint_limit = 2*X3D_ROUTE_TARGET_LIMIT,
        .connection_limit = X3D_ROUTE_LIMIT,.cascade_limit = 2*X3D_ROUTE_LIMIT,
        .once_per_timestamp = true,.ordered_connected = true};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (root == NULL) status = sulfur_event_context_create(&config,&runtime->events);
    else runtime->events = root->events;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_time_sensors_prepare(instance,&runtime->sensor_count);
    if (status == SULFUR_STATUS_SUCCESS && runtime->sensor_count != 0) {
        runtime->timer_nodes = malloc(runtime->sensor_count*sizeof(*runtime->timer_nodes));
        if (runtime->timer_nodes == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
        else for (uint32_t i = 0; i < runtime->sensor_count; ++i) runtime->timer_nodes[i] = UINT32_MAX;
    }
    if (status == SULFUR_STATUS_SUCCESS && model->node_count != 0) {
        if (model->field_count != 0) runtime->fields = calloc(model->field_count,sizeof(*runtime->fields));
        runtime->nodes = calloc(model->node_count,sizeof(*runtime->nodes));
        runtime->interactive_nodes = malloc(model->node_count*sizeof(*runtime->interactive_nodes));
        runtime->inline_nodes = malloc(model->node_count*sizeof(*runtime->inline_nodes));
        if ((model->field_count != 0 && runtime->fields == NULL) ||
            runtime->nodes == NULL || runtime->interactive_nodes == NULL || runtime->inline_nodes == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && model->motion_count != 0) {
        runtime->motions = calloc(model->motion_count,sizeof(*runtime->motions));
        if (runtime->motions == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
        else for (uint32_t i = 0; i < model->motion_count; ++i) {
            const struct x3d_motion_association *entry = &model->motions[i];
            initialize_motion_state(&runtime->motions[i],model->route_nodes[entry->motion_node].motion,entry->enabled);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && model->sound_count != 0) {
        runtime->sounds = malloc(model->sound_count*sizeof(*runtime->sounds));
        if (runtime->sounds == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
        else memcpy(runtime->sounds,model->sounds,model->sound_count*sizeof(*runtime->sounds));
    }
    if (status == SULFUR_STATUS_SUCCESS && model->audio_clip_count != 0) {
        runtime->clips = malloc(model->audio_clip_count*sizeof(*runtime->clips));
        if (runtime->clips == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
        else for (uint32_t i = 0; i < model->audio_clip_count; ++i) {
            const struct x3d_audio_clip *clip = &model->audio_clips[i];
            runtime->clips[i] = (struct x3d_runtime_clip){.pitch = clip->pitch,.gain = clip->gain,.loop = clip->loop,
                .detune = clip->detune,.frequency = clip->frequency,.position = clip->position,
                .orientation = clip->orientation,.track_view = clip->track_view,.doppler = clip->doppler,
                .identifiers = clip->identifiers,.waveform_clip = i};
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && model->route_count != 0) {
        runtime->trace = calloc(model->route_count,sizeof(*runtime->trace));
        runtime->routes = calloc(model->route_count,sizeof(*runtime->routes));
        if (runtime->trace == NULL || runtime->routes == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0; i < model->node_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const struct x3d_route_node *node = &model->route_nodes[i];
        const sulfur_scene_node *definition = sulfur_scene_get_definition(model->scene,node->definition-mapping.definition);
        struct x3d_runtime_node *state = &runtime->nodes[i];
        *state = (struct x3d_runtime_node){.transform = node->transform,.texture = node->texture,.sensor = UINT32_MAX,
            .integer_key = node->integer_key,.script_loading_enabled = node->script_load,
            .visible = node->visible,.rotation_baseline = node->transform.rotation,
            .occurrence = sulfur_scene_next_occurrence(sulfur_scene_instance_get_asset(instance),node->definition,UINT32_MAX)};
        if (definition != NULL) {
            state->navigation = definition->navigation;
            state->fog = definition->fog;
        }
        if (node->sensor != NULL) {
            struct x3d_runtime_sensor *sensor = calloc(1,sizeof(*sensor));
            if (sensor == NULL) {
                status = SULFUR_STATUS_ALLOCATION_FAILED;
                break;
            }
            state->interactive = sensor;
            sensor->index = runtime->interactive_count;
            runtime->interactive_nodes[runtime->interactive_count++] = i;
            sensor->config = *node->sensor;
            if (sensor->config.target != UINT32_MAX) sensor->config.target += mapping.definition;
            sensor->info = (sulfur_x3d_sensor_info){.node_type = node->node_type,.scope = node->scope,
                .source_node = node->source,.occurrence = state->occurrence,.enabled = node->sensor->enabled};
            snprintf(sensor->info.description,sizeof(sensor->info.description),"%s",sensor->config.description);
            sensor->first = runtime->occurrence_count;
            sensor->selected = UINT32_MAX;
            for (uint32_t o = state->occurrence; o != UINT32_MAX; o = sulfur_scene_next_occurrence(sulfur_scene_instance_get_asset(instance),node->definition,o)) {
                if (runtime->occurrence_count == X3D_SENSOR_OCCURRENCE_LIMIT) {
                    status = SULFUR_STATUS_INVALID_RANGE;
                    break;
                }
                ++sensor->count;
                ++runtime->occurrence_count;
            }
            if (sensor->config.kind == SENSOR_STRING) {
                sensor->entered = calloc(X3D_SENSOR_TEXT_LIMIT+1,1);
                if (sensor->entered == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
            }
            if (is_keyboard_sensor(sensor->config.kind) && sensor->config.enabled) {
                if (runtime->keyboard == UINT32_MAX) runtime->keyboard = i;
                else sensor->info.enabled = sensor->config.enabled = false;
            }
            runtime->has_environment |= is_region_sensor(sensor->config.kind);
            runtime->has_pointer |= is_pointing_sensor(sensor->config.kind);
        }
        if (node->kind == ROUTE_INLINE) {
            struct x3d_runtime_inline *inline_state = calloc(1,sizeof(*inline_state));
            if (inline_state == NULL) {
                status = SULFUR_STATUS_ALLOCATION_FAILED;
                break;
            }
            state->inline_state = inline_state;
            runtime->inline_nodes[runtime->inline_count++] = i;
            *inline_state = (struct x3d_runtime_inline){.load = node->inline_load,.loaded = node->inline_loaded,
                .url_count = node->inline_url_count,.bytes = node->inline_url_bytes,.started = NAN,.deadline = INFINITY,
                .interval = node->refresh_interval,.limit = node->refresh_limit,.preferred = node->inline_preferred,
                .status = node->inline_status};
            if (inline_state->bytes != 0) {
                inline_state->urls = malloc(inline_state->bytes);
                if (inline_state->urls == NULL) {
                    status = SULFUR_STATUS_ALLOCATION_FAILED;
                    break;
                }
                memcpy(inline_state->urls,node->inline_urls,inline_state->bytes);
            }
        }
        if ((node->kind == ROUTE_TIMER || node->kind == ROUTE_AUDIO_CLIP ||
            (node->kind == ROUTE_AUDIO_PROCESSOR && definition != NULL && definition->time_sensor != NULL)) &&
            state->occurrence != UINT32_MAX) {
            status = sulfur_time_sensor_find(instance,state->occurrence,&state->sensor);
            if (status == SULFUR_STATUS_SUCCESS) runtime->timer_nodes[state->sensor] = i;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && runtime->occurrence_count != 0) {
        runtime->sensor_occurrences = calloc(runtime->occurrence_count,sizeof(*runtime->sensor_occurrences));
        if (runtime->sensor_occurrences == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS && runtime->has_environment && runtime->occurrence_count != 0) {
        runtime->region_spans = malloc(runtime->occurrence_count*sizeof(*runtime->region_spans));
        runtime->region_events = malloc(3*runtime->occurrence_count*sizeof(*runtime->region_events));
        if (runtime->region_spans == NULL || runtime->region_events == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0; i < runtime->interactive_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const uint32_t index = runtime->interactive_nodes[i];
        const struct x3d_route_node *node = &model->route_nodes[index];
        const struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
        uint32_t offset = sensor->first;
        for (uint32_t o = runtime->nodes[index].occurrence; o != UINT32_MAX; o = sulfur_scene_next_occurrence(sulfur_scene_instance_get_asset(instance),node->definition,o)) {
            runtime->sensor_occurrences[offset++].occurrence = o;
        }
        for (uint32_t f = node->first_field; f != UINT32_MAX && status == SULFUR_STATUS_SUCCESS; f = model->route_fields[f].next) {
            const sulfur_x3d_field_definition *definition = model->route_fields[f].definition;
            const sulfur_event_type *payload = &route_payload_types[definition->type];
            struct x3d_runtime_field *field = &runtime->fields[f];
            field->index = f;
            field->runtime = runtime;
            status = sulfur_event_endpoint_add(runtime->events,
                &(const sulfur_event_endpoint_desc){payload,SULFUR_EVENT_OUTPUT,NULL,field},&field->output);
            if (status == SULFUR_STATUS_SUCCESS && definition->access == SULFUR_X3D_INPUT_OUTPUT) {
                status = sulfur_event_endpoint_add(runtime->events,
                    &(const sulfur_event_endpoint_desc){payload,SULFUR_EVENT_INPUT,receive_route,field},&field->input);
            }
        }
    }
    for (uint32_t i = 0; i < model->node_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const struct x3d_route_node *node = &model->route_nodes[i];
        const bool all_fields = node->kind == ROUTE_INLINE || node->kind == ROUTE_DISPLACER || node->kind == ROUTE_MOTION || hanim_transform(node->node_type) ||
            strcmp(node->node_type,"HAnimSegment") == 0;
        if (!grouping_node(node->node_type) && !all_fields) continue;
        for (uint32_t f = node->first_field; f != UINT32_MAX && status == SULFUR_STATUS_SUCCESS; f = model->route_fields[f].next) {
            const sulfur_x3d_field_definition *definition = model->route_fields[f].definition;
            if (definition->type != SULFUR_X3D_MFNODE && !all_fields) continue;
            const sulfur_event_type *payload = &route_payload_types[definition->type];
            struct x3d_runtime_field *field = &runtime->fields[f];
            field->index = f;
            field->runtime = runtime;
            if (definition->access == SULFUR_X3D_INPUT_OUTPUT && field->output == 0) {
                status = sulfur_event_endpoint_add(runtime->events,
                    &(const sulfur_event_endpoint_desc){payload,SULFUR_EVENT_OUTPUT,NULL,field},&field->output);
            }
            if (status == SULFUR_STATUS_SUCCESS && field->input == 0 && definition->access != SULFUR_X3D_OUTPUT_ONLY) {
                status = sulfur_event_endpoint_add(runtime->events,
                    &(const sulfur_event_endpoint_desc){payload,SULFUR_EVENT_INPUT,receive_route,field},&field->input);
            }
        }
    }
    for (uint32_t i = 0; i < model->route_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const struct x3d_route *route = &model->routes[i];
        runtime->routes[i].info = route->info;
        if (route->info.status != SULFUR_X3D_ROUTE_ACTIVE) continue;
        const sulfur_event_type *payload = &route_payload_types[route->info.type];
        struct x3d_runtime_field *from = &runtime->fields[route->from], *to = &runtime->fields[route->to];
        from->runtime = to->runtime = runtime;
        from->index = route->from;
        to->index = route->to;
        if (from->output == 0) {
            status = sulfur_event_endpoint_add(runtime->events,
                &(const sulfur_event_endpoint_desc){payload,SULFUR_EVENT_OUTPUT,NULL,from},&from->output);
        }
        if (status == SULFUR_STATUS_SUCCESS && to->input == 0) {
            status = sulfur_event_endpoint_add(runtime->events,
                &(const sulfur_event_endpoint_desc){payload,SULFUR_EVENT_INPUT,receive_route,to},&to->input);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            runtime->routes[i].from = from->output;
            runtime->routes[i].to = to->input;
            status = sulfur_event_connect(runtime->events,from->output,to->input,&runtime->routes[i].connection);
        }
    }
    for (uint32_t i = 0; i < model->proto_route_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const struct x3d_proto_route *route = &model->proto_routes[i];
        struct x3d_runtime_field *field = &runtime->fields[route->interface];
        field->runtime = runtime;
        field->index = route->interface;
        const sulfur_event_type *type = &route_payload_types[model->route_fields[route->interface].definition->type];
        sulfur_event_endpoint endpoint;
        sulfur_event_connection connection;
        if (route->input) {
            if (field->prototype_output == 0) {
                status = sulfur_event_endpoint_add(runtime->events,&(const sulfur_event_endpoint_desc){
                    type,SULFUR_EVENT_OUTPUT,NULL,field},&field->prototype_output);
            }
            if (status == SULFUR_STATUS_SUCCESS) status = route_endpoint(runtime,route->interface,false,&endpoint);
            if (status == SULFUR_STATUS_SUCCESS) status = route_endpoint(runtime,route->body,false,&endpoint);
            if (status == SULFUR_STATUS_SUCCESS)
                status = sulfur_event_connect(runtime->events,field->prototype_output,endpoint,&connection);
        }
        if (route->output && status == SULFUR_STATUS_SUCCESS) {
            if (field->prototype_input == 0) {
                status = sulfur_event_endpoint_add(runtime->events,&(const sulfur_event_endpoint_desc){
                    type,SULFUR_EVENT_INPUT,receive_prototype_output,field},&field->prototype_input);
            }
            if (status == SULFUR_STATUS_SUCCESS) status = route_endpoint(runtime,route->body,true,&endpoint);
            if (status == SULFUR_STATUS_SUCCESS)
                status = sulfur_event_connect(runtime->events,endpoint,field->prototype_input,&connection);
        }
    }
    for (uint32_t i = 0; runtime->has_pointer && i < model->asset->mesh_count; ++i) {
        const sulfur_scene_mesh *mesh = &model->asset->meshes[i];
        if (mesh->skin != NULL || mesh->morph_count != 0) {
            runtime->pick_deformation = true;
            break;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_x3d_runtime_destroy(runtime);
    } else {
        *out = runtime;
    }
    return status;
}

sulfur_status sulfur_x3d_runtime_create(const sulfur_x3d *model,sulfur_scene_instance *instance,sulfur_x3d_runtime **out)
{
    sulfur_status status = create_runtime(model,instance,NULL,(sulfur_scene_subscene_mapping){0},out);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = refresh_import_routes(*out);
        if (status != SULFUR_STATUS_SUCCESS) {
            sulfur_x3d_runtime_destroy(*out);
            *out = NULL;
        }
    }
    return status;
}

static const struct x3d_runtime_inline *inline_for_definition(const sulfur_x3d_runtime *runtime,uint32_t definition,
    uint32_t *scope)
{
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        const uint32_t node = runtime->inline_nodes[i];
        if (runtime->model->route_nodes[node].definition == definition) {
            *scope = runtime->model->route_nodes[node].scope;
            return runtime->nodes[node].inline_state;
        }
    }
    return NULL;
}

static bool active_scope(const sulfur_x3d_runtime *runtime,uint32_t scope)
{
    while (scope != 0) {
        const uint32_t definition = runtime->model->scope_inlines[scope]+runtime->mapping.definition;
        const struct x3d_runtime_inline *state = inline_for_definition(runtime,definition,&scope);
        if (state == NULL || !state->loaded || state->mounted != NULL) return false;
    }
    return true;
}

static const struct x3d_name_binding *resolve_import(const sulfur_x3d_runtime *runtime,uint32_t index,
    const sulfur_x3d_runtime **target,sulfur_x3d_name_info *info)
{
    const struct x3d_name_binding *entry = &runtime->model->names[index];
    *info = entry->info;
    info->scope += runtime->scope_base;
    *target = runtime;
    if (info->status == SULFUR_X3D_NAME_INVALID) return NULL;
    if (info->inline_name == NULL) {
        if (!active_scope(runtime,info->scope-runtime->scope_base)) {
            info->status = SULFUR_X3D_NAME_PENDING;
            info->target = (sulfur_x3d_node_ref){UINT32_MAX,UINT32_MAX};
            return NULL;
        }
        info->target.scope += runtime->scope_base;
        return entry;
    }
    uint32_t scope = UINT32_MAX;
    const struct x3d_route_node *inline_node = &runtime->model->route_nodes[entry->node];
    const struct x3d_runtime_node *state = &runtime->nodes[entry->node];
    const struct x3d_runtime_inline *inline_state = state->inline_state;
    if (inline_state == NULL || !active_scope(runtime,inline_node->scope)) return NULL;
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    if (sulfur_scene_get_definition(asset->native_scene,inline_node->definition) == NULL) {
        info->status = SULFUR_X3D_NAME_INVALID;
        info->diagnostic.kind = SULFUR_X3D_DIAGNOSTIC_REFERENCE;
        snprintf(info->diagnostic.reason,sizeof(info->diagnostic.reason),"Inline definition was removed");
        return NULL;
    }
    if (inline_state->loaded) {
        if (inline_state->mounted != NULL) {
            *target = inline_state->mounted;
            scope = 0;
        } else {
            const uint32_t local = inline_node->definition-runtime->mapping.definition;
            for (uint32_t i = 1; i < runtime->model->route_scope_count; ++i) {
                if (runtime->model->scope_inlines[i] == local) {
                    scope = i;
                    break;
                }
            }
        }
        const sulfur_x3d *model = (*target)->model;
        const uint32_t export_index = find_name(model,scope,0,info->node_name,false);
        if (export_index != UINT32_MAX && model->names[export_index].info.status == SULFUR_X3D_NAME_RESOLVED) {
            const struct x3d_name_binding *exported = &model->names[export_index];
            const uint32_t definition = model->route_nodes[exported->node].definition;
            if (definition == UINT32_MAX || sulfur_scene_get_definition(asset->native_scene,definition) != NULL) {
                info->status = SULFUR_X3D_NAME_RESOLVED;
                info->target = exported->info.target;
                info->target.scope += (*target)->scope_base;
                return exported;
            }
        }
        info->status = SULFUR_X3D_NAME_INVALID;
        info->diagnostic.kind = SULFUR_X3D_DIAGNOSTIC_REFERENCE;
        snprintf(info->diagnostic.reason,sizeof(info->diagnostic.reason),"Inline has no available export named %.80s",info->node_name);
    } else if (inline_state->load && inline_state->status != SULFUR_STATUS_SUCCESS && inline_state->job == NULL) {
        info->status = SULFUR_X3D_NAME_INVALID;
        info->diagnostic.kind = SULFUR_X3D_DIAGNOSTIC_REFERENCE;
        snprintf(info->diagnostic.reason,sizeof(info->diagnostic.reason),"Inline load failed");
    }
    return NULL;
}

static sulfur_status route_endpoint(sulfur_x3d_runtime *runtime,uint32_t index,bool output,sulfur_event_endpoint *out)
{
    struct x3d_runtime_field *field = &runtime->fields[index];
    const sulfur_x3d_field_definition *definition = runtime->model->route_fields[index].definition;
    sulfur_event_endpoint *endpoint = output ? &field->output : &field->input;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (*endpoint == 0) {
        const uint32_t node = runtime->model->route_fields[index].node;
        const uint32_t native = runtime->model->route_nodes[node].definition;
        const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
        const bool staged = runtime->mapped_model != NULL && runtime->scope_base >= runtime->root->next_scope;
        if (!staged && native != UINT32_MAX && sulfur_scene_get_definition(asset->native_scene,native) == NULL)
            return SULFUR_STATUS_INVALID_ARGUMENT;
        field->runtime = runtime;
        field->index = index;
        status = sulfur_event_endpoint_add(runtime->events,&(const sulfur_event_endpoint_desc){
            &route_payload_types[definition->type],output ? SULFUR_EVENT_OUTPUT : SULFUR_EVENT_INPUT,
            output ? NULL : receive_route,field},endpoint);
    }
    *out = *endpoint;
    return status;
}

static uint32_t runtime_route_field(const sulfur_x3d_runtime *runtime,const struct x3d_route_node *node,
    const char *name,bool output)
{
    const bool custom = node->kind == ROUTE_PROTOTYPE || node->kind == ROUTE_SCRIPT;
    const sulfur_x3d_field_definition *type = custom ? NULL :
        sulfur_x3d_resolve_event_field(node->node_type,name,node->major,output);
    uint32_t alias = UINT32_MAX;
    for (uint32_t field = node->first_field; field != UINT32_MAX; field = runtime->model->route_fields[field].next) {
        const sulfur_x3d_field_definition *definition = runtime->model->route_fields[field].definition;
        if (type == definition) return field;
        if (!custom) continue;
        if (strcmp(definition->name,name) == 0) return route_access(definition,output) ? field : UINT32_MAX;
        if (route_alias(definition,name,output)) alias = field;
    }
    return alias;
}

static bool route_references(sulfur_x3d_runtime *runtime,sulfur_event_connection connection)
{
    for (uint32_t i = 0; i < runtime->model->route_count; ++i) {
        if (runtime->routes[i].connection == connection) return true;
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL && route_references(mounted,connection)) return true;
    }
    return false;
}

static sulfur_status refresh_import_routes(sulfur_x3d_runtime *runtime)
{
    for (uint32_t i = 0; i < runtime->model->route_count; ++i) {
        const struct x3d_route *route = &runtime->model->routes[i];
        if (route->info.status != SULFUR_X3D_ROUTE_PENDING) continue;
        struct x3d_runtime_route *live = &runtime->routes[i];
        const uint32_t imports[] = {route->from_import,route->to_import};
        const char *names[] = {route->info.from_field,route->info.to_field};
        uint32_t fields[] = {route->from,route->to};
        sulfur_event_endpoint ends[] = {0,0};
        sulfur_x3d_runtime *owners[] = {runtime,runtime};
        bool pending = !active_scope(runtime,route->info.scope);
        const char *reason = NULL;
        for (unsigned end = 0; end < 2 && !pending && reason == NULL; ++end) {
            if (imports[end] == UINT32_MAX) continue;
            const sulfur_x3d_runtime *owner;
            sulfur_x3d_name_info imported;
            const struct x3d_name_binding *exported = resolve_import(runtime,imports[end],&owner,&imported);
            if (exported == NULL) {
                pending = imported.status == SULFUR_X3D_NAME_PENDING;
                if (!pending) reason = "ROUTE target is unavailable through IMPORT";
                continue;
            }
            owners[end] = (sulfur_x3d_runtime *)owner;
            fields[end] = runtime_route_field(owner,&owner->model->route_nodes[exported->node],names[end],end == 0);
            if (fields[end] == UINT32_MAX) reason = "Imported ROUTE field is unavailable or has incompatible access";
        }
        sulfur_x3d_field_type type = SULFUR_X3D_RAW;
        if (!pending && reason == NULL) {
            type = owners[0]->model->route_fields[fields[0]].definition->type;
            if (type != owners[1]->model->route_fields[fields[1]].definition->type) reason = "ROUTE requires identical X3D field types";
        }
        if (!pending && reason == NULL) {
            for (unsigned end = 0; end < 2; ++end) {
                const sulfur_status status = route_endpoint(owners[end],fields[end],end == 0,&ends[end]);
                if (status == SULFUR_STATUS_INVALID_ARGUMENT) {
                    reason = "ROUTE endpoint has been removed";
                    ends[0] = ends[1] = 0;
                    break;
                }
                if (status != SULFUR_STATUS_SUCCESS) return status;
            }
        }
        if (live->from != ends[0] || live->to != ends[1]) {
            const sulfur_event_connection old = live->connection;
            live->connection = 0;
            if (old != 0 && !route_references(runtime->root,old)) (void)sulfur_event_disconnect(runtime->events,old);
            live->from = ends[0];
            live->to = ends[1];
        }
        if (ends[0] != 0 && live->connection == 0) {
            sulfur_event_connection connection;
            const sulfur_status status = sulfur_event_connect(runtime->events,ends[0],ends[1],&connection);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            if (route_references(runtime->root,connection)) live->info.status = SULFUR_X3D_ROUTE_DUPLICATE;
            else live->info.status = SULFUR_X3D_ROUTE_ACTIVE;
            live->connection = connection;
        } else if (ends[0] == 0) live->info.status = pending ? SULFUR_X3D_ROUTE_PENDING : SULFUR_X3D_ROUTE_INVALID;
        live->info.type = type;
        if (reason != NULL && (live->info.diagnostic.kind == SULFUR_X3D_DIAGNOSTIC_NONE ||
            strcmp(live->info.diagnostic.reason,reason) != 0)) {
            sulfur_x3d_document_diagnostic diagnostic = route->info.diagnostic;
            diagnostic.kind = SULFUR_X3D_DIAGNOSTIC_ROUTE;
            snprintf(diagnostic.reason,sizeof(diagnostic.reason),"%s",reason);
            record_runtime_diagnostic(runtime->root,&diagnostic);
        }
        live->info.diagnostic.kind = reason == NULL ? SULFUR_X3D_DIAGNOSTIC_NONE : SULFUR_X3D_DIAGNOSTIC_ROUTE;
        snprintf(live->info.diagnostic.reason,sizeof(live->info.diagnostic.reason),"%s",reason != NULL ? reason : "");
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted == NULL) continue;
        const sulfur_status status = refresh_import_routes(mounted);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    return SULFUR_STATUS_SUCCESS;
}

uint32_t sulfur_x3d_runtime_name_count(const sulfur_x3d_runtime *runtime)
{
    if (runtime == NULL) return 0;
    uint32_t count = runtime->model->name_count;
    for (uint32_t i = 0; i < runtime->inline_count; ++i)
        count += sulfur_x3d_runtime_name_count(runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted);
    return count;
}

sulfur_status sulfur_x3d_runtime_get_name(const sulfur_x3d_runtime *runtime,uint32_t index,sulfur_x3d_name_info *info)
{
    if (runtime == NULL || info == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (index < runtime->model->name_count) {
        const sulfur_x3d_runtime *owner;
        (void)resolve_import(runtime,index,&owner,info);
        return SULFUR_STATUS_SUCCESS;
    }
    index -= runtime->model->name_count;
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        const sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        const uint32_t count = sulfur_x3d_runtime_name_count(mounted);
        if (index < count) return sulfur_x3d_runtime_get_name(mounted,index,info);
        index -= count;
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

const sulfur_x3d_route_info *sulfur_x3d_runtime_route(const sulfur_x3d_runtime *runtime,uint32_t index)
{
    return runtime != NULL && index < runtime->model->route_count ? &runtime->routes[index].info : NULL;
}

static double script_cascade_time(const sulfur_x3d_runtime *runtime);
static bool script_callbacks_pending(const sulfur_x3d_runtime *runtime,double time,bool preparing);
static bool request_scripts_prepare(sulfur_x3d_runtime *runtime,double time);

struct prepare_script_cascade {
    sulfur_x3d_runtime *runtime;
    double time;
    bool pending;
};

static void prepare_script_cascade(void *user)
{
    struct prepare_script_cascade *request = user;
    request->pending = request_scripts_prepare(request->runtime,request->time);
}

static sulfur_status dispatch_routes(sulfur_x3d_runtime *runtime)
{
    sulfur_x3d_runtime *root = runtime->root;
    size_t count = 0, pending;
    do {
        size_t limit = 256;
        if (root->script_config.worker_path != NULL) {
            struct prepare_script_cascade request = {.runtime = root};
            size_t same_cascade;
            sulfur_event_cascade *cascade = sulfur_event_capture_pending_cascade(runtime->events,&request.time,&same_cascade);
            if (cascade == NULL) return SULFUR_STATUS_SUCCESS;
            if (root->shutting_down_scripts || sulfur_x3d_runtime_scripts_initializing(root) ||
                script_callbacks_pending(root,0,true) || script_cascade_time(root) < request.time)
                request.pending = true;
            else if (sulfur_x3d_runtime_scripts_prepares_events(root))
                sulfur_event_in_cascade(runtime->events,cascade,prepare_script_cascade,&request);
            sulfur_event_release_cascade(runtime->events,cascade);
            if (request.pending) return SULFUR_STATUS_SUCCESS;
            if (same_cascade < limit) limit = same_cascade;
        }
        size_t dispatched;
        const sulfur_status status = sulfur_event_dispatch(runtime->events,limit,&dispatched);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        count += dispatched;
        sulfur_event_pending(runtime->events,&pending,NULL);
    } while (pending != 0 && count < 16*X3D_ROUTE_LIMIT);
    return pending == 0 ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_RANGE;
}

static void pump_scripts(sulfur_x3d_runtime *runtime,double time,double cascade_time,uint64_t input_order,bool allow_processed)
{
    sulfur_x3d_runtime *root = runtime->root;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        const struct x3d_route_node *node = &runtime->model->route_nodes[i];
        if (node->script_document == NULL) continue;
        struct x3d_runtime_node *state = &runtime->nodes[i];
        const bool active = !runtime->retiring_scripts && active_scope(runtime,node->scope);
        if (!active) {
            x3d_script_shutdown(state->script,root->time);
            cancel_script_job(state);
            state->script_started = false;
        }
        if (state->script == NULL && state->script_reload_ready) {
            release_script_sources(state->script_override);
            root->script_replacement_bytes -= state->script_source_bytes;
            state->script_source_bytes = state->script_next_bytes;
            state->script_next_bytes = 0;
            state->script_override = state->script_next;
            state->script_next = NULL;
            state->script_reload_ready = false;
            state->script_replaced = true;
            state->script_started = false;
        }
        const x3d_script_source *source = runtime_script_source(runtime,i);
        if (active && state->script_loading_enabled && source != NULL && state->script_job == NULL && state->script == NULL &&
            !state->script_started && !root->shutting_down_scripts) {
            state->script_started = true;
            const sulfur_status status = root->scripts < root->script_worker_limit ?
                start_script(runtime,i,time) : SULFUR_STATUS_RESOURCE_BUSY;
            if (status == SULFUR_STATUS_SUCCESS) ++root->scripts;
            else report_script(runtime,i,SULFUR_X3D_DIAGNOSTIC_DEPENDENCY,NULL,source->file,sulfur_status_string(status));
        }
        x3d_script_pump(state->script,cascade_time,input_order,allow_processed,
            !active || root->shutting_down_scripts ? NULL : script_output,report_script_result,runtime);
        if (!x3d_script_pending(state->script) && !x3d_script_available(state->script)) destroy_script_state(state);
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        struct x3d_runtime_inline *state = runtime->nodes[runtime->inline_nodes[i]].inline_state;
        if (state->mounted != NULL) pump_scripts(state->mounted,time,cascade_time,input_order,allow_processed);
        if (state->retiring != NULL) {
            pump_scripts(state->retiring,time,cascade_time,input_order,allow_processed);
            if (!sulfur_x3d_runtime_scripts_pending(state->retiring)) {
                sulfur_x3d_runtime_destroy(state->retiring);
                state->retiring = NULL;
            }
        }
    }
}

static double script_cascade_time(const sulfur_x3d_runtime *runtime)
{
    double time = INFINITY;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i)
        time = fmin(time,x3d_script_cascade_time(runtime->nodes[i].script));
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        const sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) time = fmin(time,script_cascade_time(mounted));
    }
    return time;
}

static uint64_t script_input_order(const sulfur_x3d_runtime *runtime,double time)
{
    uint64_t order = UINT64_MAX;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        const uint64_t candidate = x3d_script_input_order(runtime->nodes[i].script,time);
        if (candidate < order) order = candidate;
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        const sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) {
            const uint64_t candidate = script_input_order(mounted,time);
            if (candidate < order) order = candidate;
        }
    }
    return order;
}

static bool script_callbacks_pending(const sulfur_x3d_runtime *runtime,double time,bool preparing)
{
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        const x3d_script *script = runtime->nodes[i].script;
        if (preparing ? x3d_script_preparing(script) : x3d_script_ordinary_pending(script,time)) return true;
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        const sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL && script_callbacks_pending(mounted,time,preparing)) return true;
    }
    return false;
}

bool sulfur_x3d_runtime_scripts_pending(const sulfur_x3d_runtime *runtime)
{
    if (runtime == NULL || runtime->root->script_config.worker_path == NULL) return false;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        const struct x3d_route_node *node = &runtime->model->route_nodes[i];
        const struct x3d_runtime_node *state = &runtime->nodes[i];
        if (node->script_document != NULL &&
            (x3d_script_pending(runtime->nodes[i].script) ||
                (!runtime->retiring_scripts && active_scope(runtime,node->scope) &&
                    !runtime->root->shutting_down_scripts && (state->script_reload_ready ||
                    (state->script_loading_enabled && state->script_job == NULL && !state->script_started &&
                        runtime_script_source(runtime,i) != NULL))))) return true;
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        const struct x3d_runtime_inline *state = runtime->nodes[runtime->inline_nodes[i]].inline_state;
        if (sulfur_x3d_runtime_scripts_pending(state->mounted) || state->retiring != NULL) return true;
    }
    return false;
}

bool sulfur_x3d_runtime_scripts_initializing(const sulfur_x3d_runtime *runtime)
{
    if (runtime == NULL || runtime->root->script_config.worker_path == NULL) return false;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        const struct x3d_route_node *node = &runtime->model->route_nodes[i];
        const struct x3d_runtime_node *state = &runtime->nodes[i];
        if (node->script_document != NULL && state->script_loading_enabled && active_scope(runtime,node->scope) &&
            (x3d_script_initializing(runtime->nodes[i].script) ||
                (!runtime->root->shutting_down_scripts &&
                (state->script_next != NULL || (state->script_job == NULL && !state->script_started &&
                    runtime_script_source(runtime,i) != NULL))))) return true;
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i)
        if (sulfur_x3d_runtime_scripts_initializing(runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted)) return true;
    return false;
}

static void collect_script_stats(const sulfur_x3d_runtime *runtime,sulfur_x3d_script_stats *stats)
{
    if (runtime == NULL) return;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        const struct x3d_route_node *node = &runtime->model->route_nodes[i];
        const struct x3d_runtime_node *state = &runtime->nodes[i];
        if (node->script_document == NULL || !active_scope(runtime,node->scope)) continue;
        ++stats->declared;
        if (!state->script_loading_enabled) continue;
        if (state->script_job != NULL) ++stats->loading;
        if (x3d_script_initializing(state->script)) ++stats->initializing;
        else if (x3d_script_available(state->script)) {
            ++stats->initialized;
            if (x3d_script_pending(state->script)) ++stats->running;
        } else if (state->script_job == NULL) {
            if (runtime->root->script_config.worker_path == NULL || runtime_script_source(runtime,i) == NULL)
                ++stats->unavailable;
            else if (state->script_started) ++stats->failed;
            else ++stats->initializing;
        }
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i)
        collect_script_stats(runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted,stats);
}

sulfur_x3d_script_stats sulfur_x3d_runtime_script_stats(const sulfur_x3d_runtime *runtime)
{
    sulfur_x3d_script_stats stats = {0};
    collect_script_stats(runtime,&stats);
    return stats;
}

bool sulfur_x3d_runtime_scripts_prepares_events(const sulfur_x3d_runtime *runtime)
{
    if (runtime == NULL || runtime->root->script_config.worker_path == NULL) return false;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i)
        if (x3d_script_prepares(runtime->nodes[i].script) &&
            active_scope(runtime,runtime->model->route_nodes[i].scope)) return true;
    for (uint32_t i = 0; i < runtime->inline_count; ++i)
        if (sulfur_x3d_runtime_scripts_prepares_events(runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted)) return true;
    return false;
}

static bool request_scripts_prepare(sulfur_x3d_runtime *runtime,double time)
{
    bool requested = false;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i)
        if (active_scope(runtime,runtime->model->route_nodes[i].scope))
            requested |= x3d_script_request_prepare(runtime->nodes[i].script,time);
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) requested |= request_scripts_prepare(mounted,time);
    }
    return requested;
}

sulfur_status sulfur_x3d_runtime_enable_scripts_with_permission(sulfur_x3d_runtime *runtime,
    const sulfur_x3d_script_config *config, sulfur_x3d_script_permission_fn allow_script, void *permission_user)
{
    if (runtime == NULL || runtime->root != runtime || config == NULL ||
        config->worker_path == NULL || config->worker_path[0] != '/' || config->request_timeout_ns > UINT64_C(60000000000) ||
        (config->event_loop != NULL && !sulfur_event_loop_is_owner_thread(config->event_loop)) ||
        (config->resource_count != 0 && config->resources == NULL) || config->resource_count > 64)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    if (runtime->initialized || runtime->script_config.worker_path != NULL) return SULFUR_STATUS_RESOURCE_BUSY;
    sulfur_execution_policy *policy = NULL;
    if (config->policy != NULL) {
        if (config->policy->mode != SULFUR_EXECUTION_SANDBOXED) return SULFUR_STATUS_UNSUPPORTED;
        sulfur_status status = sulfur_execution_policy_copy(config->policy,&policy);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    size_t bytes = config->resource_count*sizeof(sulfur_x3d_script_resource);
    if (policy != NULL && config->resource_count > policy->limits.resources) {
        sulfur_execution_policy_destroy(policy);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    for (size_t i = 0; i < config->resource_count; ++i) {
        const sulfur_x3d_script_resource *entry = &config->resources[i];
        if (entry->identity == 0 || entry->data == NULL || entry->size == 0 || entry->size > (32U << 10) ||
            (policy != NULL && !sulfur_execution_policy_allows(policy,SULFUR_EXECUTION_RESOURCE,NULL,entry->identity))) {
            sulfur_execution_policy_destroy(policy);
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        bytes += entry->size;
    }
    sulfur_x3d_script_resource *resources = bytes != 0 ? malloc(bytes) : NULL;
    char *path = strdup(config->worker_path);
    if (path == NULL || (bytes != 0 && resources == NULL)) {
        free(resources);
        free(path);
        sulfur_execution_policy_destroy(policy);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (resources != NULL) {
        unsigned char *data = (unsigned char *)(resources+config->resource_count);
        for (size_t i = 0; i < config->resource_count; ++i) {
            resources[i] = config->resources[i];
            memcpy(data,resources[i].data,resources[i].size);
            resources[i].data = data;
            data += resources[i].size;
        }
    }
    runtime->script_config = *config;
    runtime->script_config.worker_path = path;
    runtime->script_config.policy = policy;
    runtime->script_config.resources = resources;
    runtime->allow_script = allow_script;
    runtime->script_permission_user = permission_user;
    runtime->script_worker_limit = policy == NULL || policy->limits.resources >= 16 ? 16 : policy->limits.resources;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_x3d_runtime_enable_scripts(sulfur_x3d_runtime *runtime,const sulfur_x3d_script_config *config)
{
    return sulfur_x3d_runtime_enable_scripts_with_permission(runtime,config,NULL,NULL);
}

const char *sulfur_x3d_runtime_script_error(const sulfur_x3d_runtime *runtime)
{
    return runtime == NULL || runtime->root->script_error[0] == '\0' ? NULL : runtime->root->script_error;
}

const sulfur_x3d_document_diagnostic *sulfur_x3d_runtime_diagnostics(const sulfur_x3d_runtime *runtime,
    size_t *count,size_t *omitted,uint64_t *revision)
{
    const sulfur_x3d_runtime *root = runtime != NULL ? runtime->root : NULL;
    if (count != NULL) *count = root != NULL ? root->runtime_diagnostic_count : 0;
    if (omitted != NULL) *omitted = root != NULL ? root->runtime_diagnostic_omitted : 0;
    if (revision != NULL) *revision = root != NULL ? root->diagnostic_revision : 0;
    return root != NULL ? root->runtime_diagnostics : NULL;
}

static void shutdown_scripts(sulfur_x3d_runtime *runtime,double time,bool retiring)
{
    runtime->retiring_scripts |= retiring;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        cancel_script_job(&runtime->nodes[i]);
        x3d_script_shutdown(runtime->nodes[i].script,time);
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) shutdown_scripts(mounted,time,retiring);
    }
}

void sulfur_x3d_runtime_shutdown_scripts(sulfur_x3d_runtime *runtime)
{
    if (runtime != NULL && !runtime->root->shutting_down_scripts) {
        runtime->root->shutting_down_scripts = true;
        shutdown_scripts(runtime->root,runtime->root->time,false);
    }
}

uint32_t sulfur_x3d_runtime_sensor_count(const sulfur_x3d_runtime *runtime)
{
    return runtime == NULL ? 0 : runtime->interactive_count;
}

const sulfur_x3d_sensor_info *sulfur_x3d_runtime_sensor(const sulfur_x3d_runtime *runtime,uint32_t index)
{
    return index < sulfur_x3d_runtime_sensor_count(runtime) ?
        &runtime->nodes[runtime->interactive_nodes[index]].interactive->info : NULL;
}

const sulfur_x3d_sensor_output *sulfur_x3d_runtime_sensor_output(const sulfur_x3d_runtime *runtime,uint32_t newest_offset)
{
    if (runtime == NULL || newest_offset >= X3D_SENSOR_OUTPUT_LIMIT || newest_offset >= runtime->recent_count) return NULL;
    return &runtime->recent[(runtime->recent_count-1-newest_offset) % X3D_SENSOR_OUTPUT_LIMIT];
}

bool sulfur_x3d_runtime_has_pointer_sensors(const sulfur_x3d_runtime *runtime)
{
    if (runtime == NULL) return false;
    if (runtime->has_pointer) return true;
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        if (sulfur_x3d_runtime_has_pointer_sensors(runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted)) return true;
    }
    return false;
}

static sulfur_x3d_runtime *keyboard_owner(sulfur_x3d_runtime *runtime)
{
    if (runtime == NULL) return NULL;
    if (runtime->keyboard != UINT32_MAX &&
        runtime->nodes[runtime->keyboard].interactive->count != 0) return runtime;
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        sulfur_x3d_runtime *owner = keyboard_owner(runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted);
        if (owner != NULL) return owner;
    }
    return NULL;
}

bool sulfur_x3d_runtime_has_text_sensor(const sulfur_x3d_runtime *runtime)
{
    const sulfur_x3d_runtime *owner = keyboard_owner((sulfur_x3d_runtime *)runtime);
    return owner != NULL && owner->nodes[owner->keyboard].interactive->config.kind == SENSOR_STRING;
}

static uint32_t runtime_viewpoint(const sulfur_x3d_runtime *runtime)
{
    uint32_t occurrence = sulfur_scene_instance_binding(runtime->instance,SULFUR_SCENE_BIND_VIEWPOINT).occurrence;
    if (occurrence == UINT32_MAX) {
        (void)sulfur_x3d_get_viewpoint(runtime->root->model,runtime->root->model->info.initial_viewpoint,&occurrence);
    }
    return occurrence;
}

static sulfur_status evaluated_sensor_camera(sulfur_x3d_runtime *runtime,double time,float aspect,
    sulfur_scene_camera_pose *pose)
{
    const uint32_t viewpoint = runtime_viewpoint(runtime);
    sulfur_status status = sulfur_scene_instance_camera_pose(runtime->instance,viewpoint,aspect,pose);
    const uint64_t revision = sulfur_scene_instance_revision(runtime->instance);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_evaluate_camera_at(runtime->instance,pose,time);
    if (status == SULFUR_STATUS_SUCCESS && revision != sulfur_scene_instance_revision(runtime->instance)) {
        status = sulfur_scene_instance_camera_pose(runtime->instance,viewpoint,aspect,pose);
    }
    return status;
}

static sulfur_status settle_regions(sulfur_x3d_runtime *runtime,double previous,double time,sulfur_status status);

static sulfur_status interactive_finish(sulfur_x3d_runtime *runtime,double time,sulfur_status status)
{
    if (status == SULFUR_STATUS_SUCCESS) status = dispatch_routes(runtime);
    if (status == SULFUR_STATUS_SUCCESS) status = advance_motion_frames(runtime,time);
    if (status == SULFUR_STATUS_SUCCESS) status = dispatch_routes(runtime);
    return settle_regions(runtime,time,time,status);
}

static bool occurrence_visible(const sulfur_x3d_runtime *runtime,uint32_t occurrence)
{
    bool visible;
    return sulfur_scene_instance_get_visible(runtime->instance,occurrence,&visible) == SULFUR_STATUS_SUCCESS && visible;
}

static uint32_t sensor_group(const sulfur_x3d_runtime *runtime,const struct x3d_runtime_sensor *sensor,uint32_t occurrence)
{
    return sensor->config.kind == SENSOR_ANCHOR ? occurrence : sulfur_scene_instance_parent(runtime->instance,occurrence);
}

static uint32_t pointing_in_group(const sulfur_x3d_runtime *runtime,const struct x3d_runtime_sensor *sensor,uint32_t group)
{
    for (uint32_t o = sensor->first; o < sensor->first+sensor->count; ++o) {
        const uint32_t occurrence = runtime->sensor_occurrences[o].occurrence;
        if (sensor_group(runtime,sensor,occurrence) == group && occurrence_visible(runtime,occurrence)) {
            return occurrence;
        }
    }
    return UINT32_MAX;
}

static sulfur_status touch_hit(sulfur_x3d_runtime *runtime,uint32_t index,uint32_t occurrence,double time,
    const sulfur_scene_pick_hit *hit)
{
    sulfur_vec3d point, normal;
    if (sulfur_scene_instance_local_hit(runtime->instance,occurrence,hit,&point,&normal) != SULFUR_STATUS_SUCCESS)
        return SULFUR_STATUS_SUCCESS;
    sulfur_status status = sensor_vector(runtime,index,"hitPoint_changed",time,point);
    if (status == SULFUR_STATUS_SUCCESS) status = sensor_vector(runtime,index,"hitNormal_changed",time,normal);
    if (status == SULFUR_STATUS_SUCCESS && hit->has_texcoord) {
        status = sensor_emit(runtime,index,"hitTexCoord_changed",time,
            &(const struct x3d_event_value){.count = 2,.scalar = {hit->texcoord.x,hit->texcoord.y}});
    }
    return status;
}

static sulfur_status begin_pointing(sulfur_x3d_runtime *runtime,uint32_t index,uint32_t occurrence,double time,
    sulfur_rayd ray,const sulfur_scene_pick_hit *hit)
{
    struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
    const struct x3d_sensor_config *config = &sensor->config;
    if (config->kind != SENSOR_TOUCH && config->kind != SENSOR_ANCHOR) {
        sulfur_mat4d world;
        if (sulfur_scene_instance_get_world_f64(runtime->instance,occurrence,&world,NULL) != SULFUR_STATUS_SUCCESS)
            return SULFUR_STATUS_SUCCESS;
        const sulfur_scene_drag_mode mode = config->kind == SENSOR_PLANE ? SULFUR_SCENE_DRAG_PLANE :
            config->kind == SENSOR_CYLINDER ? SULFUR_SCENE_DRAG_CYLINDER : SULFUR_SCENE_DRAG_SPHERE;
        const sulfur_status status = sulfur_scene_drag_begin_oriented(&sensor->drag,mode,world,config->axis,ray,
            hit->position,config->disk_angle);
        if (status == SULFUR_STATUS_INVALID_ARGUMENT || status == SULFUR_STATUS_INVALID_RANGE)
            return SULFUR_STATUS_SUCCESS;
        if (status != SULFUR_STATUS_SUCCESS) return status;
        sensor->drag_axis = config->axis;
        sensor->translation = config->offset;
        sensor->angle = config->angle;
        sensor->rotation = config->orientation;
    }
    sensor->selected = occurrence;
    sensor->info.occurrence = occurrence;
    return sensor_active(runtime,index,time,true);
}

static sulfur_status move_pointing(sulfur_x3d_runtime *runtime,uint32_t index,double time,sulfur_rayd ray)
{
    struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
    const struct x3d_sensor_config *config = &sensor->config;
    const sulfur_scene_drag_constraints constraints = {.offset = config->offset,.minimum = config->minimum,
        .maximum = config->maximum,.angle = config->angle,.minimum_angle = config->minimum_angle,
        .maximum_angle = config->maximum_angle,.orientation = config->orientation};
    sulfur_scene_drag_result result;
    if (!sulfur_scene_drag_move_constrained(&sensor->drag,ray,sensor->drag_axis,&constraints,&result))
        return SULFUR_STATUS_SUCCESS;
    const sulfur_status status = sensor_vector(runtime,index,"trackPoint_changed",time,result.track);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (config->kind == SENSOR_PLANE) {
        sensor->translation = result.translation;
        return sensor_vector(runtime,index,"translation_changed",time,sensor->translation);
    }
    if (config->kind == SENSOR_CYLINDER) {
        sensor->angle = result.angle;
        const double angle = result.angle/runtime->model->route_nodes[index].angle_unit;
        return sensor_emit(runtime,index,"rotation_changed",time,
            &(const struct x3d_event_value){.count = 4,.scalar = {result.axis.x,result.axis.y,result.axis.z,angle}});
    }
    sensor->rotation = result.rotation;
    return sensor_rotation(runtime,index,"rotation_changed",time,sensor->rotation);
}

static sulfur_status end_pointing(sulfur_x3d_runtime *runtime,uint32_t index,double time,bool release)
{
    struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
    struct x3d_sensor_config *config = &sensor->config;
    sulfur_scene_drag_end(&sensor->drag);
    sensor->selected = UINT32_MAX;
    sulfur_status status = sensor_active(runtime,index,time,false);
    if (status != SULFUR_STATUS_SUCCESS || !release) return status;
    if (config->kind == SENSOR_ANCHOR) {
        if (sensor->info.over)
            runtime->root->pending_anchor = (struct x3d_pending_anchor){.runtime = runtime,.node = index,.timestamp = time,
                .pending = true};
        return SULFUR_STATUS_SUCCESS;
    }
    if (config->kind == SENSOR_TOUCH) {
        return sensor->info.over ? sensor_number(runtime,index,"touchTime",time,time) : SULFUR_STATUS_SUCCESS;
    }
    if (!config->auto_offset) return status;
    if (config->kind == SENSOR_PLANE) {
        config->offset = sensor->translation;
        return sensor_vector(runtime,index,"offset",time,config->offset);
    }
    if (config->kind == SENSOR_CYLINDER) {
        config->angle = sensor->angle;
        return sensor_number(runtime,index,"offset",time,config->angle/runtime->model->route_nodes[index].angle_unit);
    }
    config->orientation = sensor->rotation;
    return sensor_rotation(runtime,index,"offset",time,config->orientation);
}

static sulfur_status deform_pick(const sulfur_scene_instance *instance,uint32_t occurrence,sulfur_vec3f *positions,
    sulfur_vec3f *normals,uint32_t count,void *user)
{
    (void)user;
    return sulfur_scene_deform_cpu(instance,occurrence,positions,normals,NULL,count);
}

static bool has_pointing_group(const sulfur_x3d_runtime *runtime,uint32_t group)
{
    for (uint32_t i = 0; i < runtime->interactive_count; ++i) {
        const struct x3d_runtime_sensor *sensor = runtime->nodes[runtime->interactive_nodes[i]].interactive;
        if (is_pointing_sensor(sensor->config.kind) && sensor->config.enabled &&
            pointing_in_group(runtime,sensor,group) != UINT32_MAX) return true;
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        const sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL && has_pointing_group(mounted,group)) return true;
    }
    return false;
}

static sulfur_status update_pointing(sulfur_x3d_runtime *runtime,double time,sulfur_x3d_pointer_phase phase,
    sulfur_rayd ray,const sulfur_scene_pick_hit *hit,bool scoped,uint32_t group,bool *captured)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const bool press = phase == SULFUR_X3D_POINTER_PRESS && !runtime->root->pointer_down;
    const bool release = phase == SULFUR_X3D_POINTER_RELEASE && runtime->root->pointer_down;
    for (uint32_t i = 0; i < runtime->interactive_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const uint32_t index = runtime->interactive_nodes[i];
        struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
        if (!is_pointing_sensor(sensor->config.kind) || !sensor->config.enabled) continue;
        const uint32_t occurrence = sensor->info.active ? sensor->selected :
            scoped ? pointing_in_group(runtime,sensor,group) : UINT32_MAX;
        const bool live = occurrence != UINT32_MAX && occurrence_visible(runtime,occurrence);
        const bool over = live && hit != NULL && sulfur_scene_instance_within(runtime->instance,hit->occurrence,
            sensor_group(runtime,sensor,occurrence));
        if (over) sensor->info.occurrence = occurrence;
        status = sensor_over(runtime,index,time,over);
        if (status == SULFUR_STATUS_SUCCESS && over && sensor->config.kind == SENSOR_TOUCH) {
            status = touch_hit(runtime,index,occurrence,time,hit);
        }
        if (status != SULFUR_STATUS_SUCCESS) break;
        if (sensor->info.active) {
            if (!live || release) status = end_pointing(runtime,index,time,release && live);
            else if (phase == SULFUR_X3D_POINTER_MOVE) status = move_pointing(runtime,index,time,ray);
            *captured |= sensor->info.active;
        } else if (press && over) {
            status = begin_pointing(runtime,index,occurrence,time,ray,hit);
            *captured |= sensor->info.active;
        }
    }
    for (uint32_t i = 0; i < runtime->inline_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) status = update_pointing(mounted,time,phase,ray,hit,scoped,group,captured);
    }
    return status;
}

sulfur_status sulfur_x3d_runtime_pointer(sulfur_x3d_runtime *runtime,double time,sulfur_scene_viewport viewport,
    sulfur_vec2d position,sulfur_x3d_pointer_phase phase,bool *captured)
{
    if (runtime == NULL || captured == NULL || (unsigned)phase > SULFUR_X3D_POINTER_LEAVE ||
        !(viewport.width > 0 && viewport.height > 0)) return SULFUR_STATUS_INVALID_ARGUMENT;
    *captured = false;
    if (!sulfur_x3d_runtime_has_pointer_sensors(runtime)) return SULFUR_STATUS_SUCCESS;
    const float aspect = (float)(viewport.width/viewport.height);
    sulfur_status status = sulfur_x3d_runtime_step(runtime,time,aspect);
    if (status == SULFUR_STATUS_SUCCESS && !runtime->initialized) return status;
    if (status == SULFUR_STATUS_SUCCESS) time = runtime->time;
    sulfur_scene_camera_pose pose;
    if (status == SULFUR_STATUS_SUCCESS) status = evaluated_sensor_camera(runtime,time,aspect,&pose);
    sulfur_rayd ray;
    sulfur_scene_pick_hit hit;
    bool found;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_pick_viewport(runtime->instance,&pose,viewport,
        position,phase != SULFUR_X3D_POINTER_LEAVE,runtime->pick_deformation ? deform_pick : NULL,NULL,&ray,&hit,&found);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    uint32_t group = UINT32_MAX;
    bool scoped = false;
    if (found && !runtime->pointer_down) {
        group = sulfur_scene_instance_parent(runtime->instance,hit.occurrence);
        for (;;) {
            scoped = has_pointing_group(runtime,group);
            if (scoped || group == UINT32_MAX) break;
            group = sulfur_scene_instance_parent(runtime->instance,group);
        }
    }
    status = update_pointing(runtime,time,phase,ray,found ? &hit : NULL,scoped,group,captured);
    if (phase == SULFUR_X3D_POINTER_PRESS) runtime->pointer_down |= *captured;
    if (phase == SULFUR_X3D_POINTER_RELEASE) runtime->pointer_down = false;
    return interactive_finish(runtime,time,status);
}

static sulfur_status key_sensor_input(sulfur_x3d_runtime *runtime,uint32_t index,double time,
    const sulfur_input_event *event,sulfur_x3d_key_action action)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const unsigned masks[] = {SULFUR_INPUT_MOD_SHIFT,SULFUR_INPUT_MOD_CONTROL,SULFUR_INPUT_MOD_ALT};
    const char *const names[] = {"shiftKey","controlKey","altKey"};
    for (unsigned i = 0; status == SULFUR_STATUS_SUCCESS && i < 3; ++i) {
        if ((event->modifiers ^ runtime->modifiers) & masks[i]) {
            status = sensor_number(runtime,index,names[i],time,(event->modifiers & masks[i]) != 0);
        }
    }
    runtime->modifiers = event->modifiers;
    if (status != SULFUR_STATUS_SUCCESS || event->kind == SULFUR_INPUT_MODIFIERS_CHANGED) return status;
    const bool release = event->kind == SULFUR_INPUT_KEY_RELEASED;
    const bool press = event->kind == SULFUR_INPUT_KEY_PRESSED;
    const bool committed = event->kind == SULFUR_INPUT_TEXT_COMMITTED;
    char text[5];
    bool held;
    const bool character = sulfur_input_key_text_event(runtime->held,sizeof(runtime->held)/sizeof(*runtime->held),
        event,text,&held);
    if (press) status = sensor_active(runtime,index,time,true);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (action > SULFUR_X3D_KEY_CHARACTER && action <= SULFUR_X3D_KEY_RIGHT && !committed) {
        status = sensor_number(runtime,index,release ? "actionKeyRelease" : "actionKeyPress",time,(double)action);
    } else if (character) {
        status = sensor_emit(runtime,index,release ? "keyRelease" : "keyPress",time,
            &(const struct x3d_event_value){.text = text});
    }
    if (release && status == SULFUR_STATUS_SUCCESS) status = sensor_active(runtime,index,time,held);
    return status;
}

static sulfur_status string_sensor_input(sulfur_x3d_runtime *runtime,uint32_t index,double time,
    const sulfur_input_event *event,sulfur_x3d_key_action action)
{
    struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
    const bool key = event->kind == SULFUR_INPUT_KEY_PRESSED || event->kind == SULFUR_INPUT_KEY_REPEATED;
    if (key && action == SULFUR_X3D_KEY_ESCAPE) return clear_keyboard_sensor(runtime,index,time);
    if (key && action == SULFUR_X3D_KEY_ENTER) {
        sulfur_status status = sensor_emit(runtime,index,"finalText",time,
            &(const struct x3d_event_value){.text = sensor->entered});
        if (status == SULFUR_STATUS_SUCCESS) status = clear_keyboard_sensor(runtime,index,time);
        return status;
    }
    const bool commit = event->kind == SULFUR_INPUT_TEXT_COMMITTED;
    const size_t remove = !sensor->config.deletion_allowed ? 0 :
        key && action == SULFUR_X3D_KEY_BACKSPACE ? 1 : commit ? event->delete_before : 0;
    const char *insert = commit && action != SULFUR_X3D_KEY_BACKSPACE ? event->text : NULL;
    bool changed;
    sulfur_status status = sulfur_input_edit_text(sensor->entered,X3D_SENSOR_TEXT_LIMIT+1U,
        &sensor->entered_size,remove,insert,&changed);
    if (status != SULFUR_STATUS_SUCCESS || !changed) return status;
    status = sensor_active(runtime,index,time,true);
    if (status == SULFUR_STATUS_SUCCESS) status = sensor_emit(runtime,index,"enteredText",time,
        &(const struct x3d_event_value){.text = sensor->entered});
    return status;
}

sulfur_status sulfur_x3d_runtime_key_input(sulfur_x3d_runtime *runtime,double time,const sulfur_input_event *event,
    sulfur_x3d_key_action action,bool *consumed)
{
    if (runtime == NULL || event == NULL || consumed == NULL || (unsigned)action > SULFUR_X3D_KEY_ESCAPE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *consumed = false;
    if (keyboard_owner(runtime) == NULL) return SULFUR_STATUS_SUCCESS;
    if (event->kind != SULFUR_INPUT_KEY_PRESSED && event->kind != SULFUR_INPUT_KEY_RELEASED &&
        event->kind != SULFUR_INPUT_KEY_REPEATED && event->kind != SULFUR_INPUT_TEXT_COMMITTED &&
        event->kind != SULFUR_INPUT_MODIFIERS_CHANGED) return SULFUR_STATUS_SUCCESS;
    sulfur_status status = sulfur_x3d_runtime_step(runtime,time,runtime->aspect > 0 ? runtime->aspect : 1);
    sulfur_x3d_runtime *owner = keyboard_owner(runtime);
    if (status != SULFUR_STATUS_SUCCESS || owner == NULL || !runtime->initialized) return status;
    time = runtime->time;
    const uint32_t index = owner->keyboard;
    const bool string = owner->nodes[index].interactive->config.kind == SENSOR_STRING;
    *consumed = true;
    status = string ? string_sensor_input(owner,index,time,event,action) :
        key_sensor_input(owner,index,time,event,action);
    return interactive_finish(runtime,time,status);
}

static sulfur_status cancel_runtime_input(sulfur_x3d_runtime *runtime,double time)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < runtime->interactive_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const uint32_t index = runtime->interactive_nodes[i];
        struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
        if (!is_pointing_sensor(sensor->config.kind)) continue;
        if (sensor->info.active) status = end_pointing(runtime,index,time,false);
        if (status == SULFUR_STATUS_SUCCESS) status = sensor_over(runtime,index,time,false);
    }
    if (status == SULFUR_STATUS_SUCCESS && runtime->keyboard != UINT32_MAX) {
        status = clear_keyboard_sensor(runtime,runtime->keyboard,time);
    }
    for (uint32_t i = 0; i < runtime->inline_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) status = cancel_runtime_input(mounted,time);
    }
    return status;
}

sulfur_status sulfur_x3d_runtime_cancel_input(sulfur_x3d_runtime *runtime,double time)
{
    if (runtime == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (!sulfur_x3d_runtime_has_pointer_sensors(runtime) && keyboard_owner(runtime) == NULL) return SULFUR_STATUS_SUCCESS;
    sulfur_status status = sulfur_x3d_runtime_step(runtime,time,runtime->aspect > 0 ? runtime->aspect : 1);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    runtime->pointer_down = false;
    if (!runtime->initialized) return SULFUR_STATUS_SUCCESS;
    time = runtime->time;
    return interactive_finish(runtime,time,cancel_runtime_input(runtime,time));
}

static sulfur_status collide_runtime(sulfur_x3d_runtime *runtime,double time,uint32_t hit)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < runtime->interactive_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const uint32_t index = runtime->interactive_nodes[i];
        struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
        if (sensor->config.kind != SENSOR_COLLISION || !sensor->config.enabled) continue;
        uint32_t occurrence = UINT32_MAX;
        for (uint32_t o = sensor->first; hit != UINT32_MAX && o < sensor->first+sensor->count; ++o) {
            const uint32_t candidate = runtime->sensor_occurrences[o].occurrence;
            if (sulfur_scene_instance_within(runtime->instance,hit,candidate)) {
                occurrence = candidate;
                break;
            }
        }
        const bool active = occurrence != UINT32_MAX;
        const bool entered = active && (!sensor->info.active || occurrence != sensor->info.occurrence);
        if (active) sensor->info.occurrence = occurrence;
        status = sensor_active(runtime,index,time,active);
        if (status == SULFUR_STATUS_SUCCESS && entered) status = sensor_number(runtime,index,"collideTime",time,time);
    }
    for (uint32_t i = 0; i < runtime->inline_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) status = collide_runtime(mounted,time,hit);
    }
    return status;
}

sulfur_status sulfur_x3d_runtime_collision(sulfur_x3d_runtime *runtime,double time,uint32_t hit)
{
    if (runtime == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_status status = sulfur_x3d_runtime_step(runtime,time,runtime->aspect > 0 ? runtime->aspect : 1);
    if (status == SULFUR_STATUS_SUCCESS && !runtime->initialized) return status;
    if (status == SULFUR_STATUS_SUCCESS) time = runtime->time;
    if (status == SULFUR_STATUS_SUCCESS) status = collide_runtime(runtime,time,hit);
    return interactive_finish(runtime,time,status);
}

static sulfur_status refresh_runtime_topology(sulfur_x3d_runtime *runtime,double time)
{
    const uint64_t revision = sulfur_scene_instance_structure_revision(runtime->instance);
    if (runtime->structure_revision == revision) return SULFUR_STATUS_SUCCESS;
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    uint32_t count, occurrences = 0;
    sulfur_status status = sulfur_time_sensors_prepare(runtime->instance,&count);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (count != runtime->sensor_count) {
        uint32_t *nodes = count != 0 ? realloc(runtime->timer_nodes,(size_t)count*sizeof(*nodes)) : NULL;
        if (count != 0 && nodes == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        if (count == 0) free(runtime->timer_nodes);
        runtime->timer_nodes = nodes;
        runtime->sensor_count = count;
    }
    for (uint32_t j = 0; j < count; ++j) runtime->timer_nodes[j] = UINT32_MAX;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        const struct x3d_route_node *node = &runtime->model->route_nodes[i];
        struct x3d_runtime_node *state = &runtime->nodes[i];
        state->occurrence = sulfur_scene_next_occurrence(asset,node->definition,UINT32_MAX);
        if (state->occurrence == UINT32_MAX && state->inline_state != NULL && state->inline_state->job != NULL) {
            struct x3d_runtime_inline *inline_state = state->inline_state;
            cancel_inline_job(inline_state);
            inline_state->pending = inline_state->load && !inline_state->loaded && inline_state->url_count != 0;
        }
        const uint32_t group = node->kind == ROUTE_AUDIO_PROCESSOR ? runtime_sound(runtime,node->definition) : UINT32_MAX;
        if (node->kind == ROUTE_TIMER || node->kind == ROUTE_AUDIO_CLIP ||
            (group != UINT32_MAX && !runtime->sounds[group].stream_destination &&
             audio_processor_timed(runtime->sounds[group].processor.kind))) {
            state->sensor = UINT32_MAX;
            if (state->occurrence != UINT32_MAX) {
                status = sulfur_time_sensor_find(runtime->instance,state->occurrence,&state->sensor);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                runtime->timer_nodes[state->sensor] = i;
            }
        }
        if (state->interactive != NULL) {
            for (uint32_t o = state->occurrence; o != UINT32_MAX; o = sulfur_scene_next_occurrence(asset,node->definition,o)) {
                if (occurrences == X3D_SENSOR_OCCURRENCE_LIMIT) return SULFUR_STATUS_INVALID_RANGE;
                ++occurrences;
            }
        }
    }
    struct x3d_sensor_occurrence *samples = occurrences != 0 ? calloc(occurrences,sizeof(*samples)) : NULL;
    sulfur_scene_region_span *spans = runtime->has_environment && occurrences != 0 ? malloc(occurrences*sizeof(*spans)) : NULL;
    struct x3d_region_event *events = runtime->has_environment && occurrences != 0 ? malloc(3*occurrences*sizeof(*events)) : NULL;
    if ((occurrences != 0 && samples == NULL) ||
        (runtime->has_environment && occurrences != 0 && (spans == NULL || events == NULL))) {
        free(samples);
        free(spans);
        free(events);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    uint32_t offset = 0;
    for (uint32_t i = 0; i < runtime->interactive_count; ++i) {
        const uint32_t index = runtime->interactive_nodes[i];
        struct x3d_runtime_node *state = &runtime->nodes[index];
        const struct x3d_route_node *node = &runtime->model->route_nodes[index];
        struct x3d_runtime_sensor *sensor = state->interactive;
        const uint32_t old_first = sensor->first, old_end = old_first+sensor->count;
        sensor->first = offset;
        bool selected = false;
        for (uint32_t o = state->occurrence; o != UINT32_MAX; o = sulfur_scene_next_occurrence(asset,node->definition,o)) {
            samples[offset].occurrence = o;
            for (uint32_t j = old_first; j < old_end; ++j) {
                if (runtime->sensor_occurrences[j].occurrence == o) {
                    samples[offset] = runtime->sensor_occurrences[j];
                    break;
                }
            }
            selected |= o == sensor->selected;
            ++offset;
        }
        sensor->count = offset-sensor->first;
        if (!selected && is_pointing_sensor(sensor->config.kind)) {
            if (sensor->info.active && status == SULFUR_STATUS_SUCCESS) status = end_pointing(runtime,index,time,false);
            if (status == SULFUR_STATUS_SUCCESS) status = sensor_over(runtime,index,time,false);
        }
        if (sensor->count == 0 && runtime->keyboard == index) {
            runtime->keyboard = UINT32_MAX;
            if (status == SULFUR_STATUS_SUCCESS) status = clear_keyboard_sensor(runtime,index,time);
        }
        if (!sulfur_scene_occurrence_exists(asset,sensor->info.occurrence)) sensor->info.occurrence = state->occurrence;
    }
    free(runtime->sensor_occurrences);
    free(runtime->region_spans);
    free(runtime->region_events);
    runtime->sensor_occurrences = samples;
    runtime->region_spans = spans;
    runtime->region_events = events;
    runtime->occurrence_count = occurrences;
    if (runtime->keyboard == UINT32_MAX) {
        for (uint32_t i = 0; i < runtime->interactive_count; ++i) {
            const uint32_t index = runtime->interactive_nodes[i];
            const struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
            if (sensor->count != 0 && sensor->config.enabled && is_keyboard_sensor(sensor->config.kind)) {
                runtime->keyboard = index;
                break;
            }
        }
    }
    for (uint32_t i = 0; i < runtime->model->node_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const struct x3d_route_node *node = &runtime->model->route_nodes[i];
        if (node->definition == UINT32_MAX || sulfur_scene_get_definition(asset->native_scene,node->definition) != NULL) continue;
        for (uint32_t j = node->first_field; j != UINT32_MAX && status == SULFUR_STATUS_SUCCESS; j = runtime->model->route_fields[j].next) {
            struct x3d_runtime_field *field = &runtime->fields[j];
            if (field->input != 0) {
                status = sulfur_event_endpoint_remove(runtime->events,field->input);
                if (status == SULFUR_STATUS_SUCCESS) field->input = 0;
            }
            if (status == SULFUR_STATUS_SUCCESS && field->output != 0) {
                status = sulfur_event_endpoint_remove(runtime->events,field->output);
                if (status == SULFUR_STATUS_SUCCESS) field->output = 0;
            }
            if (status == SULFUR_STATUS_SUCCESS && field->prototype_input != 0) {
                status = sulfur_event_endpoint_remove(runtime->events,field->prototype_input);
                if (status == SULFUR_STATUS_SUCCESS) field->prototype_input = 0;
            }
            if (status == SULFUR_STATUS_SUCCESS && field->prototype_output != 0) {
                status = sulfur_event_endpoint_remove(runtime->events,field->prototype_output);
                if (status == SULFUR_STATUS_SUCCESS) field->prototype_output = 0;
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) runtime->structure_revision = revision;
    return status;
}

static sulfur_status advance_runtime_timers(sulfur_x3d_runtime *runtime,double time)
{
    runtime->error = SULFUR_STATUS_SUCCESS;
    sulfur_status status = refresh_runtime_topology(runtime,time);
    if (status == SULFUR_STATUS_SUCCESS) status = announce_audio_fields(runtime,time);
    if (status == SULFUR_STATUS_SUCCESS) status = advance_motion_frames(runtime,time);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_time_sensors_step(runtime->instance,time,receive_time_output,runtime);
    if (status == SULFUR_STATUS_SUCCESS) status = runtime->error;
    if (status == SULFUR_STATUS_SUCCESS) status = dispatch_routes(runtime);
    if (status == SULFUR_STATUS_SUCCESS) status = advance_motion_frames(runtime,time);
    if (status == SULFUR_STATUS_SUCCESS) status = dispatch_routes(runtime);
    return status;
}

static int compare_region_events(const void *a,const void *b)
{
    const struct x3d_region_event *left = a, *right = b;
    if (left->time != right->time) return left->time < right->time ? -1 : 1;
    return left->order < right->order ? -1 : left->order > right->order ? 1 : 0;
}

static bool sample_region(sulfur_x3d_runtime *runtime,const struct x3d_sensor_config *config,
    struct x3d_sensor_occurrence *state,const sulfur_scene_camera_pose *camera,bool interpolate,
    sulfur_scene_region_span *span)
{
    const uint32_t occurrence = state->occurrence;
    *span = (sulfur_scene_region_span){.occurrence = occurrence};
    const bool sampled = state->region.sampled;
    state->region.sampled = false;
    sulfur_mat4d world;
    if (!config->enabled || !occurrence_visible(runtime,occurrence) ||
        !(config->size.x > 0 && config->size.y > 0 && config->size.z > 0) ||
        sulfur_scene_instance_get_world_f64(runtime->instance,occurrence,&world,NULL) != SULFUR_STATUS_SUCCESS) return false;
    if (config->kind == SENSOR_VISIBILITY) {
        if (!sulfur_scene_region_visible(config->center,config->size,world,camera,runtime->root->aspect)) return false;
        span->enter = span->exit = 1;
        return true;
    }
    sulfur_mat4d tracked;
    const sulfur_vec3d *pivot = NULL;
    if (config->kind == SENSOR_TRANSFORM) {
        const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
        uint32_t target = sulfur_scene_next_occurrence(asset,config->target,UINT32_MAX);
        if (target == UINT32_MAX) return false;
        const uint32_t group = sulfur_scene_instance_parent(runtime->instance,occurrence);
        for (uint32_t o = target; o != UINT32_MAX; o = sulfur_scene_next_occurrence(asset,config->target,o)) {
            if (sulfur_scene_instance_within(runtime->instance,o,group)) {
                target = o;
                break;
            }
        }
        if (sulfur_scene_instance_get_world_f64(runtime->instance,target,&tracked,NULL) != SULFUR_STATUS_SUCCESS) return false;
    } else {
        if (sulfur_quatd_to_mat4(camera->orientation,&tracked) != SULFUR_STATUS_SUCCESS) return false;
        tracked.m[3] = camera->origin.x;
        tracked.m[7] = camera->origin.y;
        tracked.m[11] = camera->origin.z;
        pivot = &camera->pivot;
    }
    state->region.sampled = sampled;
    return sulfur_scene_region_track(config->center,config->size,world,tracked,pivot,interpolate,&state->region,span);
}

struct region_event_target {
    sulfur_x3d_runtime *runtime;
    uint32_t index;
};

static void queue_region_event(uint32_t occurrence,double time,
    sulfur_scene_region_change change,sulfur_scene_region_pose pose,void *user)
{
    const struct region_event_target *target = user;
    sulfur_x3d_runtime *runtime = target->runtime;
    const uint32_t order = runtime->region_event_count++;
    runtime->region_events[order] = (struct x3d_region_event){.index = target->index,.occurrence = occurrence,
        .order = order,.time = time,.change = change,.pose = pose};
}

static void collect_region_events(sulfur_x3d_runtime *runtime,uint32_t index,double previous,double now,
    const sulfur_scene_camera_pose *camera)
{
    struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
    sulfur_scene_region_span *spans = runtime->region_spans;
    uint32_t count = 0;
    for (uint32_t j = sensor->first; j < sensor->first+sensor->count; ++j) {
        if (sample_region(runtime,&sensor->config,&runtime->sensor_occurrences[j],camera,now > previous,&spans[count])) ++count;
    }
    const sulfur_scene_region_pose old = {sensor->position,sensor->pivot,sensor->orientation};
    struct region_event_target target = {runtime,index};
    sulfur_scene_region_transitions(spans,count,previous,now,sensor->info.active,sensor->info.occurrence,
        old,sensor->config.kind != SENSOR_VISIBILITY,queue_region_event,&target);
}

static sulfur_status emit_region_pose(sulfur_x3d_runtime *runtime,const struct x3d_region_event *event,
    bool force)
{
    struct x3d_runtime_sensor *sensor = runtime->nodes[event->index].interactive;
    if (!sensor->config.enabled || sensor->config.kind == SENSOR_VISIBILITY) return SULFUR_STATUS_SUCCESS;
    const sulfur_scene_region_pose *pose = &event->pose;
    force |= sensor->info.occurrence != event->occurrence;
    const sulfur_vec3d dp = sulfur_vec3d_sub(pose->position,sensor->position);
    const sulfur_vec3d dc = sulfur_vec3d_sub(pose->pivot,sensor->pivot);
    const sulfur_quatd a = pose->orientation, b = sensor->orientation;
    const double similarity = fabs(a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (force || sulfur_vec3d_dot(dp,dp) > 1e-20) {
        status = sensor_vector(runtime,event->index,"position_changed",event->time,pose->position);
    }
    if (status == SULFUR_STATUS_SUCCESS && (force || similarity < 1-1e-12)) {
        status = sensor_rotation(runtime,event->index,"orientation_changed",event->time,pose->orientation);
    }
    if (status == SULFUR_STATUS_SUCCESS && sensor->config.kind == SENSOR_PROXIMITY &&
        (force || sulfur_vec3d_dot(dc,dc) > 1e-20)) {
        const sulfur_scene_navigation nav = sulfur_scene_instance_navigation(runtime->instance,runtime_viewpoint(runtime));
        if (sulfur_scene_navigation_allows(&nav,SULFUR_SCENE_NAV_LOOKAT)) {
            status = sensor_vector(runtime,event->index,"centerOfRotation_changed",event->time,pose->pivot);
        }
    }
    sensor->position = pose->position;
    sensor->orientation = pose->orientation;
    sensor->pivot = pose->pivot;
    return status;
}

static sulfur_status evaluate_regions(sulfur_x3d_runtime *runtime,double previous,double now)
{
    if (!runtime->has_environment) return SULFUR_STATUS_SUCCESS;
    sulfur_scene_camera_pose camera;
    sulfur_status status = evaluated_sensor_camera(runtime,now,runtime->root->aspect,&camera);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    runtime->region_event_count = 0;
    for (uint32_t i = 0; i < runtime->interactive_count; ++i) {
        const uint32_t index = runtime->interactive_nodes[i];
        if (is_region_sensor(runtime->nodes[index].interactive->config.kind)) {
            collect_region_events(runtime,index,previous,now,&camera);
        }
    }
    if (runtime->region_event_count > 1) {
        qsort(runtime->region_events,runtime->region_event_count,sizeof(*runtime->region_events),compare_region_events);
    }
    for (uint32_t i = 0; i < runtime->region_event_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const struct x3d_region_event *event = &runtime->region_events[i];
        const uint32_t index = event->index;
        struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
        if (i == 0 || event->time != runtime->region_events[i-1].time) {
            status = advance_runtime_timers(runtime,event->time);
        }
        if (status != SULFUR_STATUS_SUCCESS) break;
        if (event->change == SULFUR_SCENE_REGION_ENTER) {
            status = sensor_active(runtime,index,event->time,true);
            if (status == SULFUR_STATUS_SUCCESS) status = sensor_number(runtime,index,"enterTime",event->time,event->time);
        }
        if (status == SULFUR_STATUS_SUCCESS) status = emit_region_pose(runtime,event,event->change != SULFUR_SCENE_REGION_MOVE);
        sensor->info.occurrence = event->occurrence;
        if (status == SULFUR_STATUS_SUCCESS && event->change == SULFUR_SCENE_REGION_EXIT) {
            status = sensor_active(runtime,index,event->time,false);
            if (status == SULFUR_STATUS_SUCCESS) status = sensor_number(runtime,index,"exitTime",event->time,event->time);
        }
        if (status == SULFUR_STATUS_SUCCESS && (i+1 == runtime->region_event_count ||
            event->time != runtime->region_events[i+1].time)) status = dispatch_routes(runtime);
    }
    return status;
}

static sulfur_status refresh_runtime_tree(sulfur_x3d_runtime *runtime,double time)
{
    sulfur_status status = refresh_runtime_topology(runtime,time);
    for (uint32_t i = 0; i < runtime->inline_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) status = refresh_runtime_tree(mounted,time);
    }
    return status;
}

static sulfur_status evaluate_runtime_regions(sulfur_x3d_runtime *runtime,double previous,double time,bool *changed)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (runtime->has_environment) {
        status = evaluate_regions(runtime,previous,time);
        *changed |= runtime->region_event_count != 0;
    }
    for (uint32_t i = 0; i < runtime->inline_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) status = evaluate_runtime_regions(mounted,previous,time,changed);
    }
    return status;
}

static bool has_pointer_capture(const sulfur_x3d_runtime *runtime)
{
    for (uint32_t i = 0; i < runtime->interactive_count; ++i) {
        const struct x3d_runtime_sensor *sensor = runtime->nodes[runtime->interactive_nodes[i]].interactive;
        if (sensor->info.active && is_pointing_sensor(sensor->config.kind)) return true;
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        const sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL && has_pointer_capture(mounted)) return true;
    }
    return false;
}

static sulfur_status settle_regions(sulfur_x3d_runtime *runtime,double previous,double time,sulfur_status status)
{
    for (unsigned pass = 0; pass < 8 && status == SULFUR_STATUS_SUCCESS; ++pass) {
        const bool topology_changed = runtime->structure_revision != sulfur_scene_instance_structure_revision(runtime->instance);
        status = refresh_runtime_tree(runtime,time);
        if (status == SULFUR_STATUS_SUCCESS && topology_changed) status = refresh_import_routes(runtime);
        if (status == SULFUR_STATUS_SUCCESS) status = dispatch_routes(runtime);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_update_at(runtime->instance,time);
        if (status != SULFUR_STATUS_SUCCESS) break;
        if (runtime->structure_revision != sulfur_scene_instance_structure_revision(runtime->instance)) continue;
        bool changed = false;
        status = evaluate_runtime_regions(runtime,previous,time,&changed);
        if (!changed) break;
        previous = time;
    }
    if (status == SULFUR_STATUS_SUCCESS && !sulfur_scene_instance_is_evaluated(runtime->instance)) {
        status = sulfur_scene_instance_update_at(runtime->instance,time);
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        runtime->structure_revision != sulfur_scene_instance_structure_revision(runtime->instance)) {
        status = SULFUR_STATUS_INVALID_RANGE;
    }
    if (runtime->pointer_down && !has_pointer_capture(runtime)) runtime->pointer_down = false;
    return status;
}

static bool inline_refresh_due(const struct x3d_runtime_inline *state,double time)
{
    return state->loaded && state->interval > 0 && state->deadline <= time &&
        (state->limit == 0 || state->deadline-state->started <= state->limit);
}

static void initialize_inline_refresh(sulfur_x3d_runtime *runtime,double time)
{
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        struct x3d_runtime_inline *state = runtime->nodes[runtime->inline_nodes[i]].inline_state;
        if (!isfinite(state->started)) {
            state->started = time;
            if (state->loaded && state->interval > 0) state->deadline = time+state->interval;
        }
        if (state->mounted != NULL) initialize_inline_refresh(state->mounted,time);
    }
}

static sulfur_x3d_runtime *runtime_in_scope(sulfur_x3d_runtime *runtime,uint32_t scope)
{
    if (runtime == NULL) return NULL;
    if (scope-runtime->scope_base < runtime->model->route_scope_count) return runtime;
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        sulfur_x3d_runtime *found = runtime_in_scope(mounted,scope);
        if (found != NULL) return found;
    }
    return NULL;
}

uint32_t sulfur_x3d_runtime_inline_count(const sulfur_x3d_runtime *runtime)
{
    if (runtime == NULL) return 0;
    uint32_t count = runtime->inline_count;
    for (uint32_t i = 0; i < runtime->inline_count; ++i)
        count += sulfur_x3d_runtime_inline_count(runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted);
    return count;
}

sulfur_status sulfur_x3d_runtime_get_inline(const sulfur_x3d_runtime *runtime,uint32_t index,sulfur_x3d_inline_info *out)
{
    if (out == NULL || runtime == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (index >= runtime->inline_count) {
        index -= runtime->inline_count;
        for (uint32_t i = 0; i < runtime->inline_count; ++i) {
            const sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
            const uint32_t count = sulfur_x3d_runtime_inline_count(mounted);
            if (index < count) return sulfur_x3d_runtime_get_inline(mounted,index,out);
            index -= count;
        }
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t id = runtime->inline_nodes[index];
    const struct x3d_route_node *node = &runtime->model->route_nodes[id];
    const struct x3d_runtime_inline *state = runtime->nodes[id].inline_state;
    *out = (sulfur_x3d_inline_info){.node = {runtime->scope_base+node->scope,node->source},.load = state->load,.loaded = state->loaded,
        .loading = state->job != NULL,
        .pending = state->pending || state->job != NULL,.status = state->status};
    if (state->mounted != NULL && state->mounted->model->info.unsupported_count != 0)
        out->diagnostic = &state->mounted->model->info.first_unsupported;
    return SULFUR_STATUS_SUCCESS;
}

uint32_t sulfur_x3d_runtime_motion_count(const sulfur_x3d_runtime *runtime)
{
    if (runtime == NULL) return 0;
    uint32_t count = runtime->model->motion_count;
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        count += sulfur_x3d_runtime_motion_count(runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted);
    }
    return count;
}

sulfur_status sulfur_x3d_runtime_get_motion(const sulfur_x3d_runtime *runtime,uint32_t index,sulfur_x3d_motion_info *info)
{
    if (runtime == NULL || info == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (index < runtime->model->motion_count) {
        const struct x3d_motion_state *state = &runtime->motions[index];
        const uint32_t route_node = runtime->model->motions[index].motion_node;
        const struct x3d_motion *motion = runtime_motion(runtime,route_node);
        const struct x3d_runtime_node *node = &runtime->nodes[route_node];
        *info = (sulfur_x3d_motion_info){.name = motion->name,.frame = state->player.frame,.frame_count = motion->frame_count,
            .description = node->motion_description != NULL ? node->motion_description : motion->description,
            .loa = node->has_motion_loa ? node->motion_loa : motion->loa,
            .start_frame = state->player.first,.end_frame = state->player.last,.frame_increment = state->player.increment,.frame_duration = state->player.duration,
            .elapsed_time = state->player.running ? state->player.elapsed : 0,.enabled = state->enabled && state->associated,
            .running = state->player.running && isfinite(state->player.deadline),.loop = state->player.loop};
        return SULFUR_STATUS_SUCCESS;
    }
    index -= runtime->model->motion_count;
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        const sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        const uint32_t count = sulfur_x3d_runtime_motion_count(mounted);
        if (index < count) return sulfur_x3d_runtime_get_motion(mounted,index,info);
        index -= count;
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

double sulfur_x3d_runtime_motion_deadline(const sulfur_x3d_runtime *runtime)
{
    double next = INFINITY;
    if (runtime == NULL) return next;
    for (uint32_t i = 0; i < runtime->model->motion_count; ++i) {
        const struct x3d_motion_state *state = &runtime->motions[i];
        if (state->enabled && state->associated) next = fmin(next,state->player.deadline);
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        next = fmin(next,sulfur_x3d_runtime_motion_deadline(runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted));
    }
    return next;
}

double sulfur_x3d_runtime_inline_deadline(const sulfur_x3d_runtime *runtime)
{
    double next = INFINITY;
    if (runtime == NULL) return next;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i)
        if (runtime->nodes[i].script_job_ready || runtime->nodes[i].texture_job_ready) return runtime->root->time;
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        const struct x3d_runtime_node *node = &runtime->nodes[runtime->inline_nodes[i]];
        const struct x3d_runtime_inline *state = node->inline_state;
        next = fmin(next,sulfur_x3d_runtime_inline_deadline(state->mounted));
        if (node->occurrence == UINT32_MAX || !state->load || state->job != NULL || state->retiring != NULL) continue;
        if (state->pending) return runtime->root->time;
        if (inline_refresh_due(state,INFINITY)) next = fmin(next,state->deadline);
    }
    return next;
}

void sulfur_x3d_inline_job_cancel(sulfur_x3d_inline_job *job)
{
    if (job != NULL) atomic_store_explicit(&job->cancelled,true,memory_order_release);
}

bool sulfur_x3d_inline_job_cancelled(const sulfur_x3d_inline_job *job)
{
    return job == NULL || atomic_load_explicit(&job->cancelled,memory_order_acquire);
}

bool sulfur_x3d_inline_job_is_script(const sulfur_x3d_inline_job *job)
{
    return job != NULL && job->script;
}

bool sulfur_x3d_inline_job_is_image(const sulfur_x3d_inline_job *job)
{
    return job != NULL && job->texture;
}

void sulfur_x3d_inline_job_destroy(sulfur_x3d_inline_job *job)
{
    if (job == NULL || atomic_fetch_sub_explicit(&job->references,1,memory_order_acq_rel) != 1) return;
    free(job->base);
    free(job->ancestors);
    free(job->urls);
    free(job->alternatives);
    release_script_sources(job->scripts);
    if (job->script) atomic_fetch_sub_explicit(&job->budget->script_jobs,1,memory_order_relaxed);
    release_replacement_image(job->replacement);
    if (job->image_work_bytes != 0)
        atomic_fetch_sub_explicit(&job->budget->image_bytes,job->image_work_bytes,memory_order_relaxed);
    release_inline_budget(job->budget);
    sulfur_x3d_destroy(job->model);
    free(job);
}

sulfur_status sulfur_x3d_runtime_take_inline(sulfur_x3d_runtime *runtime,double time,sulfur_x3d_inline_job **out)
{
    if (runtime == NULL || out == NULL || !isfinite(time) || runtime->stepping) return SULFUR_STATUS_INVALID_ARGUMENT;
    *out = NULL;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        struct x3d_runtime_node *node = &runtime->nodes[i];
        if (!node->script_job_ready) continue;
        node->script_job_ready = false;
        atomic_fetch_add_explicit(&node->script_job->references,1,memory_order_relaxed);
        *out = node->script_job;
        return SULFUR_STATUS_SUCCESS;
    }
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        struct x3d_runtime_node *node = &runtime->nodes[i];
        if (!node->texture_job_ready) continue;
        node->texture_job_ready = false;
        atomic_fetch_add_explicit(&node->texture_job->references,1,memory_order_relaxed);
        *out = node->texture_job;
        return SULFUR_STATUS_SUCCESS;
    }
    initialize_inline_refresh(runtime,time);
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        const uint32_t index = runtime->inline_nodes[i];
        struct x3d_runtime_inline *state = runtime->nodes[index].inline_state;
        if (!state->load || state->job != NULL || state->retiring != NULL || state->url_count == 0 ||
            (!state->pending && !inline_refresh_due(state,time))) continue;
        const struct x3d_route_node *node = &runtime->model->route_nodes[index];
        const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
        if (sulfur_scene_next_occurrence(asset,node->definition,UINT32_MAX) == UINT32_MAX) continue;
        sulfur_x3d_runtime *root = runtime->root;
        struct x3d_inline_budget *budget = root->inline_budget;
        const uint32_t depth = runtime->inline_depth+node->inline_depth+1;
        if (depth > root->model->composition_limits.max_inline_depth ||
            sulfur_asset_transfer_remaining(budget->transfer).requests == 0 ||
            node->inline_ancestor_bytes > X3D_URL_BYTES-runtime->inline_ancestor_bytes) {
            state->status = SULFUR_STATUS_INVALID_RANGE;
            state->pending = false;
            state->deadline = INFINITY;
            continue;
        }
        sulfur_x3d_inline_job *job = calloc(1,sizeof(*job));
        if (job == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        atomic_init(&job->references,1);
        atomic_init(&job->cancelled,false);
        job->base = strdup(node->inline_source);
        job->urls = malloc(state->bytes);
        job->ancestor_bytes = runtime->inline_ancestor_bytes+node->inline_ancestor_bytes;
        if (job->ancestor_bytes != 0) job->ancestors = malloc(job->ancestor_bytes);
        if (job->base == NULL || job->urls == NULL || (job->ancestor_bytes != 0 && job->ancestors == NULL)) {
            sulfur_x3d_inline_job_destroy(job);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        memcpy(job->urls,state->urls,state->bytes);
        if (runtime->inline_ancestor_bytes != 0) memcpy(job->ancestors,runtime->inline_ancestors,runtime->inline_ancestor_bytes);
        if (node->inline_ancestor_bytes != 0)
            memcpy(job->ancestors+runtime->inline_ancestor_bytes,node->inline_ancestors,node->inline_ancestor_bytes);
        job->count = state->url_count;
        job->index = index;
        job->scope_base = runtime->scope_base;
        job->depth = depth;
        job->max_dependency_depth = root->model->composition_limits.max_inline_depth;
        job->budget = budget;
        atomic_fetch_add_explicit(&budget->references,1,memory_order_relaxed);
        job->preferred = state->loaded ? state->preferred : 0;
        job->status = SULFUR_STATUS_RESOURCE_BUSY;
        state->pending = false;
        state->job = job;
        atomic_fetch_add_explicit(&job->references,1,memory_order_relaxed);
        *out = job;
        return SULFUR_STATUS_SUCCESS;
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted == NULL) continue;
        const sulfur_status status = sulfur_x3d_runtime_take_inline(mounted,time,out);
        if (status != SULFUR_STATUS_RESOURCE_BUSY) return status;
    }
    return SULFUR_STATUS_RESOURCE_BUSY;
}

struct runtime_inline_resolution {
    sulfur_x3d_inline_job *job;
    sulfur_x3d_config host;
    sulfur_asset_transfer_scope transfer;
};

static bool runtime_inline_cancelled(void *data)
{
    struct runtime_inline_resolution *resolution = data;
    return sulfur_x3d_inline_job_cancelled(resolution->job) ||
        (resolution->host.cancelled != NULL && resolution->host.cancelled(resolution->host.cancel_user));
}

static sulfur_status resolve_runtime_inline(const char *source,const char *reference,size_t limit,void *data,
    sulfur_asset_resource *resource,sulfur_asset_location *location)
{
    struct runtime_inline_resolution *resolution = data;
    if (runtime_inline_cancelled(resolution)) return SULFUR_STATUS_RESOURCE_BUSY;
    const sulfur_x3d_config *host = &resolution->host;
    const sulfur_asset_resolver resolver = {host->resolve_relative,host->resolve,host->resolve_user};
    sulfur_status status = sulfur_asset_transfer_resolve(resolution->job->budget->transfer,&resolution->transfer,
        &resolver,source,reference,limit,true,resource,location);
    const sulfur_x3d_inline_job *job = resolution->job;
    if (status == SULFUR_STATUS_SUCCESS &&
        sulfur_asset_location_in_ancestry(location,reference,job->ancestors,job->ancestor_bytes)) {
        status = SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        if (resource->release != NULL) resource->release(resource->data,resource->user);
        *resource = (sulfur_asset_resource){0};
        location->resolved = location->effective = NULL;
    }
    return status;
}

static void retain_job_diagnostic(sulfur_x3d_inline_job *job)
{
    enum { MAX_ALTERNATIVES = 8 };
    if (job->alternatives == NULL)
        job->alternatives = malloc(MAX_ALTERNATIVES * sizeof(*job->alternatives));
    if (job->alternatives != NULL && job->alternative_count < MAX_ALTERNATIVES)
        job->alternatives[job->alternative_count++] = job->diagnostic;
    else
        ++job->alternative_omitted;
}

static void report_job_diagnostics(sulfur_x3d_runtime *runtime, sulfur_x3d_inline_job *job, bool recovered)
{
    sulfur_x3d_runtime *root = runtime->root;
    const struct x3d_route_node *node = &runtime->model->route_nodes[job->index];
    for (size_t i = 0; i < job->alternative_count; ++i) {
        const sulfur_x3d_document_diagnostic *attempt = &job->alternatives[i];
        sulfur_x3d_document_diagnostic diagnostic = *attempt;
        if (diagnostic.source[0] == '\0') {
            diagnostic = runtime_diagnostic_value(runtime, job->index, attempt->kind, "url",
                attempt->effective_url, attempt->reason);
            const char *source = x3d_document_url_source(node->document, node->document_node, "url", &diagnostic);
            if (source != NULL) snprintf(diagnostic.source, sizeof(diagnostic.source), "%s", source);
        }
        diagnostic.recovered = recovered;
        record_runtime_diagnostic(root, &diagnostic);
    }
    root->runtime_diagnostic_omitted += job->alternative_omitted;
    if (job->alternative_omitted != 0) ++root->diagnostic_revision;
}

static sulfur_status load_script_urls(struct runtime_inline_resolution *resolution,const char *const *urls)
{
    sulfur_x3d_inline_job *job = resolution->job;
    x3d_script_source **slot = &job->scripts;
    sulfur_status status = SULFUR_STATUS_TRANSFER_FAILED;
    size_t kept = 0;
    for (size_t attempt = 0, i; kept < 8 && !runtime_inline_cancelled(resolution) &&
        sulfur_asset_next_alternative(urls,job->count,SIZE_MAX,&attempt,&i);) {
        const char *body = inline_ecmascript(urls[i]);
        const bool external = body == NULL;
        const char *name = job->base;
        size_t length = body != NULL ? strlen(body) : 0;
        sulfur_asset_resource resource = {0};
        sulfur_asset_location location = {0};
        if (body == NULL && other_script_language(urls[i])) {
            status = SULFUR_STATUS_UNSUPPORTED;
            conversion_diagnostic(&job->diagnostic, SULFUR_X3D_DIAGNOSTIC_SCRIPT_LANGUAGE, NULL, "url",
                "Unsupported script language");
            retain_job_diagnostic(job);
            continue;
        }
        bool retrieval = false;
        if (body == NULL) {
            status = resolve_runtime_inline(job->base,urls[i],MAX_SCRIPT_SOURCE,resolution,&resource,&location);
            retrieval = status != SULFUR_STATUS_SUCCESS;
            if (status == SULFUR_STATUS_SUCCESS) {
                if (resource.size != 0 && memchr(resource.data,0,resource.size) == NULL) {
                    body = resource.data;
                    length = resource.size;
                    name = location.effective != NULL ? location.effective :
                        location.resolved != NULL ? location.resolved : urls[i];
                } else status = SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        if (body != NULL)
            status = copy_script_source(&job->script_bytes,slot,body,length,strlen(name) < 1024 ? name : "X3D Script",
                external,location.effective != NULL ? location.effective : location.resolved);
        if (status != SULFUR_STATUS_SUCCESS) {
            conversion_diagnostic(&job->diagnostic, status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
                retrieval ? SULFUR_X3D_DIAGNOSTIC_IO : SULFUR_X3D_DIAGNOSTIC_RESOURCE_DECODING, NULL, "url",
                location.failure_reason[0] != '\0' ? location.failure_reason : sulfur_status_string(status));
            resource_diagnostic_url(&job->diagnostic, &location, urls[i]);
            retain_job_diagnostic(job);
        }
        if (resource.release != NULL) resource.release(resource.data,resource.user);
        if (status == SULFUR_STATUS_ALLOCATION_FAILED) return status;
        if (*slot != NULL) {
            ++kept;
            slot = &(*slot)->next;
        }
    }
    return kept != 0 ? SULFUR_STATUS_SUCCESS : status;
}

static sulfur_status load_texture_urls(struct runtime_inline_resolution *resolution, const char *const *urls)
{
    sulfur_x3d_inline_job *job = resolution->job;
    const uint32_t duration = resolution->host.composition.max_duration_ms;
    const asset_deadline deadline = asset_deadline_start(duration != 0 ? duration : 30000,runtime_inline_cancelled,resolution);
    sulfur_image_limits limits = {.max_dimension = X3D_IMAGE_DIMENSION,.max_source_bytes = X3D_IMAGE_SOURCE_BYTES,
        .max_decoded_bytes = 32U << 20,.max_temporary_bytes = 64U << 20,.max_jpeg_coefficient_bytes = 32U << 20,
        .retain_png_samples = true};
    struct x3d_inline_budget *budget = job->budget;
    if (limits.max_decoded_bytes > budget->max_image_bytes) limits.max_decoded_bytes = budget->max_image_bytes;
    if (limits.max_decoded_bytes < 4) return SULFUR_STATUS_INVALID_RANGE;
    sulfur_status status = SULFUR_STATUS_TRANSFER_FAILED;
    for (size_t attempt = 0, i; asset_deadline_status(&deadline) == SULFUR_STATUS_SUCCESS &&
        sulfur_asset_next_alternative(urls,job->count,SIZE_MAX,&attempt,&i);) {
        const bool data = strncmp(urls[i],"data:",5) == 0;
        sulfur_asset_resource resource = {0};
        sulfur_asset_location location = {0};
        status = data ? SULFUR_STATUS_SUCCESS : resolve_runtime_inline(job->base,urls[i],
            limits.max_source_bytes,resolution,&resource,&location);
        const bool retrieval = status != SULFUR_STATUS_SUCCESS;
        asset_decoded_image decoded = {0};
        if (!retrieval) {
            size_t embedded = 0;
            const size_t remaining = sulfur_asset_transfer_remaining(budget->transfer).bytes;
            status = asset_image_decode_resource(&resource,data ? urls[i] : NULL,NULL,false,resource.size,
                remaining,&embedded,&limits,&deadline,&decoded);
            if (embedded != 0 && !sulfur_asset_transfer_charge_bytes(budget->transfer,embedded))
                status = SULFUR_STATUS_INVALID_RANGE;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            const size_t bytes = asset_image_retained_bytes(decoded.image)+sizeof(struct x3d_replacement_image)+sizeof(sulfur_image);
            if (!reserve_inline_bytes(&budget->image_bytes,bytes,budget->max_image_bytes)) {
                status = SULFUR_STATUS_INVALID_RANGE;
            } else {
                job->replacement = malloc(sizeof(*job->replacement));
                if (job->replacement == NULL) {
                    atomic_fetch_sub_explicit(&budget->image_bytes,bytes,memory_order_relaxed);
                    status = SULFUR_STATUS_ALLOCATION_FAILED;
                } else {
                    atomic_fetch_add_explicit(&budget->references,1,memory_order_relaxed);
                    *job->replacement = (struct x3d_replacement_image){decoded.image,budget,bytes};
                    const unsigned components = asset_image_source_components(decoded.image);
                    job->image = (sulfur_scene_texture_image){decoded.image,decoded.transparent,
                        components >= 3,components % 2 == 0};
                    sulfur_asset_resource_release(&resource);
                    return SULFUR_STATUS_SUCCESS;
                }
            }
        }
        sulfur_image_destroy(decoded.image);
        conversion_diagnostic(&job->diagnostic,status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
            retrieval ? SULFUR_X3D_DIAGNOSTIC_IO : SULFUR_X3D_DIAGNOSTIC_RESOURCE_DECODING,NULL,"url",
            location.failure_reason[0] != '\0' ? location.failure_reason : sulfur_status_string(status));
        resource_diagnostic_url(&job->diagnostic,&location,data ? "data URI" : urls[i]);
        retain_job_diagnostic(job);
        sulfur_asset_resource_release(&resource);
        if (status == SULFUR_STATUS_ALLOCATION_FAILED || status == SULFUR_STATUS_RESOURCE_BUSY) break;
    }
    const sulfur_status interruption = asset_deadline_status(&deadline);
    return interruption != SULFUR_STATUS_SUCCESS ? interruption : status;
}

sulfur_status sulfur_x3d_inline_job_load(sulfur_x3d_inline_job *job,const sulfur_x3d_config *config)
{
    if (job == NULL || config == NULL || job->finished) return SULFUR_STATUS_INVALID_ARGUMENT;
    struct runtime_inline_resolution resolution = {.job = job,.host = *config,.transfer.limit = {
        config->composition.max_requests != 0 ? config->composition.max_requests : job->budget->max_requests,
        config->composition.max_transfer_bytes != 0 ? config->composition.max_transfer_bytes : job->budget->max_transfer}};
    sulfur_x3d_config effective = *config;
    effective.resolve_relative = resolve_runtime_inline;
    effective.resolve_user = &resolution;
    effective.cancelled = runtime_inline_cancelled;
    effective.cancel_user = &resolution;
    effective.suppress_headlight = true;
    if (effective.composition.max_inline_depth == 0 || effective.composition.max_inline_depth > job->max_dependency_depth)
        effective.composition.max_inline_depth = job->max_dependency_depth;
    const asset_deadline deadline = asset_deadline_start(effective.composition.max_duration_ms,
        runtime_inline_cancelled, &resolution);
    const char *origin = job->ancestor_bytes != 0 ? job->ancestors : job->base;
    char *root = origin != NULL && *origin == '/' && config->resolve_relative == asset_resolve_location ?
        asset_parent_directory(origin) : NULL;
    asset_load_scope scope = {.root = root, .deadline = &deadline};
    const bool owner = asset_scope_begin(&scope);
    sulfur_status status = SULFUR_STATUS_TRANSFER_FAILED;
    const char *urls[X3D_URL_COUNT], *cursor = job->urls;
    for (size_t i = 0; i < job->count; ++i) {
        urls[i] = cursor;
        cursor += strlen(cursor)+1;
    }
    if (job->texture) {
        status = load_texture_urls(&resolution,urls);
        job->status = runtime_inline_cancelled(&resolution) ? SULFUR_STATUS_RESOURCE_BUSY : status;
        job->finished = true;
        asset_scope_end(&scope, owner);
        free(root);
        return job->status;
    }
    if (job->script) {
        status = load_script_urls(&resolution,urls);
        job->status = runtime_inline_cancelled(&resolution) ? SULFUR_STATUS_RESOURCE_BUSY : status;
        job->finished = true;
        asset_scope_end(&scope, owner);
        free(root);
        return job->status;
    }
    const size_t limit = config->limits.max_bytes != 0 ? config->limits.max_bytes : 16U << 20;
    for (size_t attempt = 0, index; !runtime_inline_cancelled(&resolution) &&
        sulfur_asset_next_alternative(urls,job->count,job->preferred,&attempt,&index);) {
        sulfur_asset_resource resource = {0};
        sulfur_asset_location location = {0};
        job->diagnostic = (sulfur_x3d_document_diagnostic){0};
        status = resolve_runtime_inline(job->base,urls[index],limit,&resolution,&resource,&location);
        if (status == SULFUR_STATUS_SUCCESS) {
            const char *source = location.effective != NULL ? location.effective :
                location.resolved != NULL ? location.resolved : urls[index];
            sulfur_scene_document_format format;
            status = sulfur_scene_document_identify(resource.data, resource.size, source, &format);
            if (status == SULFUR_STATUS_SUCCESS && format == SULFUR_SCENE_DOCUMENT_X3D) {
                sulfur_x3d_document *document = NULL;
                status = sulfur_x3d_document_load_memory(resource.data, resource.size, source, &effective,
                    &job->diagnostic, &document);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = convert_document(document,job->depth,&job->diagnostic,&job->model);
                }
                sulfur_x3d_document_destroy(document);
            } else if (status == SULFUR_STATUS_SUCCESS) {
                sulfur_x3d_config defaults;
                sulfur_x3d_config_default(&defaults);
                const size_t retained = effective.composition.max_geometry_bytes != 0 ?
                    effective.composition.max_geometry_bytes : defaults.composition.max_geometry_bytes;
                status = prepare_model_inline(&resource, source, format, &effective, retained, &job->diagnostic, &job->model);
            }
            if (status == SULFUR_STATUS_UNSUPPORTED && job->diagnostic.kind == SULFUR_X3D_DIAGNOSTIC_NONE) {
                const sulfur_x3d_diagnostic_kind kind = inline_encoding_diagnostic(&resource);
                conversion_diagnostic(&job->diagnostic, kind, NULL, "url", kind == SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED ?
                    "Unsupported Inline encoding" : "Unrecognized Inline scene data");
            }
        }
        if (status != SULFUR_STATUS_SUCCESS && job->diagnostic.kind == SULFUR_X3D_DIAGNOSTIC_NONE) {
            conversion_diagnostic(&job->diagnostic, status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
                SULFUR_X3D_DIAGNOSTIC_IO, NULL, "url",
                location.failure_reason[0] != '\0' ? location.failure_reason : sulfur_status_string(status));
        }
        if (status != SULFUR_STATUS_SUCCESS)
            resource_diagnostic_url(&job->diagnostic,&location,urls[index]);
        if (resource.release != NULL) resource.release(resource.data,resource.user);
        if (status == SULFUR_STATUS_SUCCESS) {
            job->preferred = index;
            break;
        }
        if (status == SULFUR_STATUS_ALLOCATION_FAILED) break;
        retain_job_diagnostic(job);
    }
    if (runtime_inline_cancelled(&resolution)) status = SULFUR_STATUS_RESOURCE_BUSY;
    job->status = status;
    job->finished = true;
    asset_scope_end(&scope, owner);
    free(root);
    return status;
}

static void release_inline_subscene(void *owner)
{
    sulfur_x3d_destroy(owner);
}

sulfur_status sulfur_x3d_runtime_complete_inline(sulfur_x3d_runtime *runtime,sulfur_x3d_inline_job *job,double time)
{
    if (runtime == NULL || job == NULL || runtime->stepping || !isfinite(time) ||
        (!sulfur_x3d_inline_job_cancelled(job) && !job->finished)) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_x3d_runtime *root = runtime->root;
    runtime = runtime_in_scope(root,job->scope_base);
    if (runtime == NULL || runtime->scope_base != job->scope_base || job->index >= runtime->model->node_count)
        return SULFUR_STATUS_RESOURCE_BUSY;
    if (job->texture) {
        struct x3d_runtime_node *state = &runtime->nodes[job->index];
        if (state->texture_job != job) return SULFUR_STATUS_RESOURCE_BUSY;
        const struct x3d_route_node *node = &runtime->model->route_nodes[job->index];
        sulfur_status status = sulfur_x3d_inline_job_cancelled(job) ? SULFUR_STATUS_RESOURCE_BUSY : job->status;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_instance_set_definition_texture_image(runtime->instance,node->targets,
                node->target_count,&node->binding->image_binding,job->image,job->replacement,release_replacement_image);
            if (status == SULFUR_STATUS_SUCCESS) job->replacement = NULL;
        }
        if (status != SULFUR_STATUS_RESOURCE_BUSY) {
            report_job_diagnostics(runtime, job, status == SULFUR_STATUS_SUCCESS);
            if (status != SULFUR_STATUS_SUCCESS && status != job->status)
                runtime_diagnostic(runtime, job->index, SULFUR_X3D_DIAGNOSTIC_RUNTIME_UPDATE,
                    "url", NULL, sulfur_status_string(status));
        }
        state->texture_job = NULL;
        state->texture_job_ready = false;
        sulfur_x3d_inline_job_destroy(job);
        return status;
    }
    if (job->script) {
        struct x3d_runtime_node *state = &runtime->nodes[job->index];
        if (state->script_job != job) return SULFUR_STATUS_RESOURCE_BUSY;
        sulfur_status status = sulfur_x3d_inline_job_cancelled(job) ? SULFUR_STATUS_RESOURCE_BUSY : job->status;
        if (status == SULFUR_STATUS_SUCCESS &&
            job->url_bytes+job->script_bytes > MAX_SCRIPT_BYTES-root->script_replacement_bytes+state->script_url_bytes)
            status = SULFUR_STATUS_INVALID_RANGE;
        if (status == SULFUR_STATUS_SUCCESS) {
            state->script_next = job->scripts;
            state->script_next_bytes = job->script_bytes;
            job->scripts = NULL;
            free(state->script_urls);
            state->script_urls = job->urls;
            state->script_url_count = job->count;
            root->script_replacement_bytes -= state->script_url_bytes;
            root->script_replacement_bytes += job->url_bytes+job->script_bytes;
            state->script_url_bytes = job->url_bytes;
            job->urls = NULL;
        }
        if (status != SULFUR_STATUS_RESOURCE_BUSY) {
            report_job_diagnostics(runtime, job, status == SULFUR_STATUS_SUCCESS);
            if (status != SULFUR_STATUS_SUCCESS && status != job->status)
                report_script(runtime, job->index, SULFUR_X3D_DIAGNOSTIC_LIMIT, "url", job->base, sulfur_status_string(status));
        }
        state->script_reload_ready = true;
        state->script_job = NULL;
        state->script_job_ready = false;
        sulfur_x3d_inline_job_destroy(job);
        return status;
    }
    struct x3d_runtime_inline *state = runtime->nodes[job->index].inline_state;
    if (state == NULL || state->job != job) return SULFUR_STATUS_RESOURCE_BUSY;
    if (sulfur_x3d_inline_job_cancelled(job)) {
        state->deadline = INFINITY;
        state->status = SULFUR_STATUS_RESOURCE_BUSY;
        cancel_inline_job(state);
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_status status = sulfur_x3d_runtime_step(root,time,root->aspect > 0 ? root->aspect : 1);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    runtime = runtime_in_scope(root,job->scope_base);
    if (runtime == NULL) return SULFUR_STATUS_RESOURCE_BUSY;
    state = runtime->nodes[job->index].inline_state;
    if (state->job != job || sulfur_x3d_inline_job_cancelled(job)) return SULFUR_STATUS_RESOURCE_BUSY;
    const struct x3d_route_node *node = &runtime->model->route_nodes[job->index];
    state->deadline = INFINITY;
    if (job->status == SULFUR_STATUS_SUCCESS) {
        const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
        const sulfur_scene_node *inline_node = sulfur_scene_get_definition(asset->native_scene,node->definition);
        const uint32_t child_definitions = inline_definition_slots(job->model->asset);
        bool fits = true;
        for (unsigned i = 0; i < 3; ++i) {
            const size_t available = root->model->inline_retained_limit[i]-root->inline_retained[i];
            const size_t edits = i == 0 ? sulfur_scene_instance_mesh_edit_bytes(runtime->instance) : 0;
            fits &= edits <= available && job->model->retained_bytes[i] <= available - edits;
        }
        if (inline_node == NULL || sulfur_scene_next_occurrence(asset,node->definition,UINT32_MAX) == UINT32_MAX) {
            status = SULFUR_STATUS_RESOURCE_BUSY;
        } else if (!fits || job->model->route_scope_count > UINT32_MAX - root->next_scope ||
            job->model->route_scope_count > root->model->composition_limits.max_documents - root->inline_scopes_retained ||
            job->model->inline_depth > root->model->composition_limits.max_inline_depth-job->depth ||
            job->model->composed_nodes > root->model->composition_limits.max_nodes-root->inline_nodes_retained ||
            child_definitions >= root->model->composition_limits.max_definitions ||
            sulfur_scene_definition_slots(asset) >
                root->model->composition_limits.max_definitions-child_definitions-1) {
            status = SULFUR_STATUS_INVALID_RANGE;
        } else {
            const double authored_scale = inline_node->local.m[0];
            const double ratio = job->model->asset->unit_meters/node->inline_unit_meters/authored_scale;
            sulfur_scene_subscene_mapping mapping = {.definition = sulfur_scene_definition_slots(asset)+1,
                .mesh = asset->mesh_count,.camera = asset->camera_count,.light = asset->light_count};
            sulfur_x3d_runtime *mounted = NULL;
            status = create_runtime(job->model,runtime->instance,root,mapping,&mounted);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_scene_instance_replace_subscene(runtime->instance,node->definition,job->model->asset,ratio,
                    release_inline_subscene,job->model,&mapping);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                retire_inline_runtime(state,time);
                state->mounted = mounted;
                if (mounted != NULL) {
                    mounted->inline_depth = job->depth;
                    mounted->inline_ancestors = job->ancestors;
                    mounted->inline_ancestor_bytes = job->ancestor_bytes;
                    job->ancestors = NULL;
                    job->ancestor_bytes = 0;
                }
                root->next_scope += job->model->route_scope_count;
                root->inline_scopes_retained += job->model->route_scope_count;
                root->inline_nodes_retained += job->model->composed_nodes;
                for (unsigned i = 0; i < 3; ++i) root->inline_retained[i] += job->model->retained_bytes[i];
                mounted->account_inline = true;
                for (size_t i = 0; i < job->model->info.diagnostic_count; ++i)
                    record_runtime_diagnostic(root,&job->model->info.diagnostics[i]);
                root->runtime_diagnostic_omitted += job->model->info.dropped_diagnostic_count;
                if (job->model->info.dropped_diagnostic_count != 0) ++root->diagnostic_revision;
                job->model = NULL;
                state->loaded = true;
                state->preferred = job->preferred;
                state->deadline = state->interval > 0 ? time+state->interval : INFINITY;
            } else sulfur_x3d_runtime_destroy(mounted);
        }
    } else status = job->status;
    if (status != SULFUR_STATUS_RESOURCE_BUSY) {
        report_job_diagnostics(runtime, job, status == SULFUR_STATUS_SUCCESS);
        if (status != SULFUR_STATUS_SUCCESS &&
            (status != job->status || (job->alternative_count == 0 && job->alternative_omitted == 0)))
            runtime_diagnostic(runtime, job->index, status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
                SULFUR_X3D_DIAGNOSTIC_CONVERSION, "url", job->diagnostic.effective_url, sulfur_status_string(status));
    }
    state->status = status;
    state->job = NULL;
    sulfur_x3d_inline_job_destroy(job);
    return status == SULFUR_STATUS_SUCCESS ? interactive_finish(root,time,status) : status;
}

static sulfur_status prepare_streamed_voice(const struct x3d_audio_clip *clip,struct x3d_runtime_voice *voice)
{
    sulfur_audio_decoder_info info;
    sulfur_status status = open_audio_decoder(clip->encoded,clip->encoded_size,&voice->decoder,&info);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    voice->decoded_format = info.format;
    voice->decoded_format.sample_type = SULFUR_AUDIO_SAMPLE_F32;
    voice->decoded_format.layout = SULFUR_AUDIO_INTERLEAVED;
    const sulfur_audio_format mono = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,.layout = SULFUR_AUDIO_INTERLEAVED,
        .sample_rate = info.format.sample_rate,.channel_count = 1,.channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}};
    status = sulfur_audio_buffer_create(&voice->decoded_format,X3D_AUDIO_BLOCK_FRAMES,&voice->block);
    if (status == SULFUR_STATUS_SUCCESS) {
        voice->mono = malloc(X3D_AUDIO_BLOCK_FRAMES * sizeof(*voice->mono));
        if (voice->mono == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_audio_sound_create_stream(&mono,(size_t)info.format.sample_rate * X3D_AUDIO_STREAM_QUEUE_SECONDS,
            &voice->sound);
    return status;
}

static sulfur_status feed_voice(struct x3d_runtime_voice *voice,bool loop)
{
    sulfur_audio_source *stream = NULL;
    size_t writable = 0;
    sulfur_status status = sulfur_audio_sound_get_stream(voice->sound,&stream);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_source_stream_writable(stream,&writable);
    sulfur_audio_buffer_view block;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_buffer_get_view(voice->block,&block);
    bool rewound = false;
    while (status == SULFUR_STATUS_SUCCESS && writable > 0) {
        block.frames = writable < X3D_AUDIO_BLOCK_FRAMES ? writable : X3D_AUDIO_BLOCK_FRAMES;
        size_t read = 0;
        status = sulfur_audio_decoder_read(voice->decoder,&block,&read);
        if (status != SULFUR_STATUS_SUCCESS) break;
        if (read == 0) {
            if (!loop || rewound) {
                status = sulfur_audio_source_stream_end(stream);
                break;
            }
            status = sulfur_audio_decoder_seek(voice->decoder,0);
            rewound = true;
            continue;
        }
        rewound = false;
        block.frames = read;
        sulfur_audio_buffer_view_downmix_mono(&block,voice->mono);
        const sulfur_audio_buffer_view mono = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
            .layout = SULFUR_AUDIO_INTERLEAVED,.sample_rate = voice->decoded_format.sample_rate,.channel_count = 1,
            .channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}},.planes = {voice->mono},.frames = read};
        size_t written = 0;
        status = sulfur_audio_source_stream_write(stream,&mono,&written);
        writable -= written;
    }
    return status;
}

static sulfur_status restart_streamed_voice(struct x3d_runtime_voice *voice)
{
    sulfur_audio_source *stream = NULL;
    sulfur_status status = sulfur_audio_sound_get_stream(voice->sound,&stream);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_decoder_seek(voice->decoder,0);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_source_stream_clear(stream);
    return status;
}

static sulfur_status microphone_generate(void *stream,uint64_t frame,const sulfur_audio_buffer_view *destination,
    size_t *generated)
{
    (void)frame;
    sulfur_status status = sulfur_audio_stream_read(stream,destination,generated);
    if (status == SULFUR_STATUS_SUCCESS && *generated < destination->frames) {
        sulfur_audio_buffer_view silence;
        status = sulfur_audio_buffer_view_slice(destination,*generated,destination->frames-*generated,&silence);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_buffer_view_silence(&silence);
        if (status == SULFUR_STATUS_SUCCESS) *generated = destination->frames;
    }
    return status;
}

static sulfur_status prepare_oscillator(const struct x3d_audio_clip *clip,const struct x3d_runtime_clip *playback,
    uint32_t sample_rate,struct x3d_runtime_voice *voice)
{
    const sulfur_audio_graph_desc desc = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
        .layout = SULFUR_AUDIO_PLANAR,.sample_rate = sample_rate,.channel_count = 1,
        .channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}},.node_capacity = 2,.connection_capacity = 1};
    sulfur_status status = sulfur_audio_graph_create(&desc,&voice->graph);
    sulfur_audio_node *output;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_graph_get_output(voice->graph,&output);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_graph_create_oscillator(voice->graph,
        clip->wave != NULL ? SULFUR_AUDIO_OSCILLATOR_SINE : clip->waveform,&voice->oscillator);
    if (status == SULFUR_STATUS_SUCCESS && clip->wave != NULL)
        status = sulfur_audio_node_set_periodic_wave(voice->oscillator,clip->wave);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_audio_node_set_param(voice->oscillator,SULFUR_AUDIO_PARAM_FREQUENCY,playback->frequency);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_audio_node_set_param(voice->oscillator,SULFUR_AUDIO_PARAM_DETUNE,playback->detune);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_node_connect(voice->oscillator,0,output,0);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_node_start(voice->oscillator,0);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_audio_sound_create_generator(&desc.format,sulfur_audio_graph_generate,voice->graph,&voice->sound);
    return status;
}

static void audio_runtime_diagnostic(sulfur_x3d_runtime *runtime,uint32_t definition,const char *field,const char *reason,
    sulfur_x3d_diagnostic_kind kind)
{
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        if (runtime->model->route_nodes[i].definition == definition + runtime->mapping.definition) {
            runtime_diagnostic(runtime,i,kind,field,NULL,reason);
            return;
        }
    }
}

static bool audio_output_owner(const sulfur_x3d_runtime *runtime,uint32_t occurrence,struct x3d_runtime_voice *voice,
    uint32_t *emitter)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    *emitter = occurrence;
    voice->source = voice->destination = UINT32_MAX;
    for (uint32_t parent = sulfur_scene_instance_parent(runtime->instance,occurrence); parent != UINT32_MAX;
         parent = sulfur_scene_instance_parent(runtime->instance,parent)) {
        uint32_t definition;
        if (sulfur_scene_get_occurrence_definition(asset,parent,&definition) != SULFUR_STATUS_SUCCESS) break;
        const uint32_t group = runtime_sound(runtime,definition);
        if (group == UINT32_MAX) continue;
        if (runtime->sounds[group].processor.kind != 0) return false;
        if (runtime->sounds[group].destination) {
            voice->destination = group;
            break;
        }
        if (voice->source == UINT32_MAX) {
            voice->source = group;
            *emitter = parent;
        }
    }
    return voice->source != UINT32_MAX || voice->destination != UINT32_MAX;
}

static sulfur_status validate_audio_output(sulfur_x3d_runtime *runtime,const struct x3d_runtime_voice *voice,
    sulfur_audio_layout *layout,bool *available)
{
    struct x3d_runtime_audio *audio = runtime->root->audio;
    *available = false;
    sulfur_status status = sulfur_audio_renderer_get_layout(audio->config.renderer,layout);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (voice->destination != UINT32_MAX) {
        const struct x3d_sound *destination = &runtime->sounds[voice->destination];
        const char *mismatch = destination_mismatch(audio,destination,layout);
        if (mismatch != NULL) {
            audio_runtime_diagnostic(runtime,destination->definition,mismatch,
                "The host renderer does not match the authored audio destination",
                SULFUR_X3D_DIAGNOSTIC_DEPENDENCY);
            return SULFUR_STATUS_SUCCESS;
        }
    }
    if (voice->source != UINT32_MAX && runtime->sounds[voice->source].hrtf) {
        bool binaural;
        status = sulfur_audio_renderer_is_binaural(audio->config.renderer,&binaural);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (!binaural) audio_runtime_diagnostic(runtime,runtime->sounds[voice->source].definition,"enableHRTF",
            "The host supplied a speaker renderer without an HRTF",
                SULFUR_X3D_DIAGNOSTIC_DEPENDENCY);
    }
    *available = true;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status prepare_audio_input(sulfur_x3d_runtime *runtime,uint32_t clip_index,uint32_t occurrence,
    struct x3d_runtime_voice *voice)
{
    struct x3d_runtime_audio *audio = runtime->root->audio;
    const struct x3d_audio_clip *clip = runtime_audio_clip(runtime,clip_index);
    const struct x3d_runtime_clip *playback = &runtime->clips[clip_index];
    voice->clip = clip_index;
    if (clip->kind == AUDIO_LISTENER || (clip->kind <= AUDIO_BUFFER && !audio_clip_loaded(clip)))
        return SULFUR_STATUS_SUCCESS;
    sulfur_status status = sulfur_time_sensor_find(runtime->instance,occurrence,&voice->sensor);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (clip->kind == AUDIO_OSCILLATOR) {
        const struct x3d_audio_clip *waveform = playback->waveform_clip != UINT32_MAX ?
            &runtime->model->audio_clips[playback->waveform_clip] : &(const struct x3d_audio_clip){
                .waveform = SULFUR_AUDIO_OSCILLATOR_SINE};
        status = prepare_oscillator(waveform,playback,audio->config.sample_rate,voice);
    } else if (clip->kind == AUDIO_MICROPHONE || clip->kind == AUDIO_STREAM) {
        sulfur_audio_stream *capture = NULL;
        size_t readable;
        sulfur_audio_format format;
        if (clip->kind == AUDIO_STREAM && audio->config.resolve_stream != NULL) {
            status = audio->config.resolve_stream(audio->config.stream_user,false,NULL,
                (const char *const *)playback->identifiers.values,playback->identifiers.count,&capture);
        } else if (clip->kind == AUDIO_MICROPHONE && audio->config.capture != NULL) {
            status = audio->config.capture(audio->config.capture_user,clip->device,&capture);
        } else status = SULFUR_STATUS_UNSUPPORTED;
        if (status != SULFUR_STATUS_SUCCESS || sulfur_audio_stream_readable(capture,&readable) != SULFUR_STATUS_SUCCESS) {
            audio_runtime_diagnostic(runtime,clip->definition,clip->kind == AUDIO_STREAM ? "streamIdentifier" : "mediaDeviceID",
                "The host did not supply a readable audio stream",
                SULFUR_X3D_DIAGNOSTIC_DEPENDENCY);
            return SULFUR_STATUS_SUCCESS;
        }
        status = sulfur_audio_stream_get_format(capture,&format);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_audio_sound_create_generator(&format,microphone_generate,capture,&voice->sound);
    } else {
        status = clip->resource != NULL ? sulfur_audio_sound_create(clip->resource,&voice->sound) :
            prepare_streamed_voice(clip,voice);
        const float pitch = clip->kind == AUDIO_BUFFER ? playback->pitch * exp2f(playback->detune / 1200.f) : playback->pitch;
        if (status == SULFUR_STATUS_SUCCESS)
            status = clip->kind == AUDIO_BUFFER ? sulfur_audio_sound_set_playback_rate(voice->sound,pitch) :
                sulfur_audio_sound_set_pitch(voice->sound,pitch);
        if (status == SULFUR_STATUS_SUCCESS && clip->kind == AUDIO_BUFFER)
            status = sulfur_audio_sound_set_loop_region(voice->sound,clip->loop_first,clip->loop_end);
        if (status == SULFUR_STATUS_SUCCESS && voice->decoder == NULL)
            status = sulfur_audio_sound_set_looping(voice->sound,playback->loop);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_sound_set_sample_rate(voice->sound,audio->config.sample_rate);
    return status;
}

static sulfur_status attach_audio_output(sulfur_x3d_runtime *runtime,uint32_t occurrence,struct x3d_runtime_voice *voice)
{
    sulfur_audio_format format;
    sulfur_status status = sulfur_audio_sound_get_format(voice->sound,&format);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = voice->source != UINT32_MAX && format.channel_count == 1 ?
            sulfur_audio_element_create_object_based(voice->sound,&voice->element) :
            sulfur_audio_element_create_spatial_channels(voice->sound,&voice->element);
    }
    const sulfur_scene_audio_emitter properties = sound_emitter(runtime,voice);
    const struct x3d_runtime_audio *audio = runtime->root->audio;
    for (size_t i = 0; i < audio->output_count && status == SULFUR_STATUS_SUCCESS; ++i)
        status = sulfur_scene_audio_attach(audio->outputs[i].bridge,occurrence,voice->element,&properties);
    return status;
}

static sulfur_status prepare_voice(sulfur_x3d_runtime *runtime,uint32_t clip,uint32_t occurrence,
    struct x3d_runtime_voice *voice)
{
    uint32_t emitter;
    *voice = (struct x3d_runtime_voice){0};
    if (!audio_output_owner(runtime,occurrence,voice,&emitter)) return SULFUR_STATUS_SUCCESS;
    sulfur_audio_layout layout;
    bool available;
    sulfur_status status = validate_audio_output(runtime,voice,&layout,&available);
    if (status == SULFUR_STATUS_SUCCESS && available) status = prepare_audio_input(runtime,clip,occurrence,voice);
    if (status == SULFUR_STATUS_SUCCESS && voice->sound != NULL) status = attach_audio_output(runtime,emitter,voice);
    return status;
}

static sulfur_status create_audio_processor(sulfur_x3d_runtime *runtime,struct x3d_runtime_voice *voice,
    struct x3d_graph_node *entry,const struct x3d_audio_processor *processor)
{
    struct x3d_runtime_graph *processing = voice->processing;
    sulfur_audio_graph *graph = voice->graph;
    const uint32_t capacity = processing->channel_capacity;
    sulfur_audio_channel_config channels = processor->channels;
    sulfur_status status;
    switch (processor->kind) {
    case SULFUR_AUDIO_NODE_GAIN:
        status = sulfur_audio_graph_create_gain(graph,&entry->node);
        break;
    case SULFUR_AUDIO_NODE_DELAY: {
        struct x3d_runtime_audio *audio = runtime->root->audio;
        const double sample_rate = audio->config.sample_rate;
        const double maximum = fmax(processor->max_delay,1 / sample_rate);
        const double frames = ceil(maximum * sample_rate) + SULFUR_AUDIO_GRAPH_BLOCK_FRAMES + 2;
        const double bytes = frames * capacity * sizeof(float);
        if (bytes > X3D_AUDIO_DELAY_BYTES - audio->delay_bytes) return SULFUR_STATUS_INVALID_RANGE;
        status = sulfur_audio_graph_create_delay(graph,maximum,&entry->node);
        if (status == SULFUR_STATUS_SUCCESS) {
            processing->delay_bytes += (size_t)bytes;
            audio->delay_bytes += (size_t)bytes;
            status = sulfur_audio_node_set_param(entry->node,SULFUR_AUDIO_PARAM_DELAY_TIME,(float)processor->delay);
        }
        break;
    }
    case SULFUR_AUDIO_NODE_BIQUAD:
        status = sulfur_audio_graph_create_biquad(graph,processor->filter,&entry->node);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_audio_node_set_param(entry->node,SULFUR_AUDIO_PARAM_FREQUENCY,processor->frequency);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_audio_node_set_param(entry->node,SULFUR_AUDIO_PARAM_DETUNE,processor->detune);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_audio_node_set_param(entry->node,SULFUR_AUDIO_PARAM_Q,processor->quality);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_audio_node_set_param(entry->node,SULFUR_AUDIO_PARAM_GAIN,processor->gain);
        break;
    case SULFUR_AUDIO_NODE_CONVOLVER: {
        if (channels.mode == SULFUR_AUDIO_CHANNELS_MAX) channels.mode = SULFUR_AUDIO_CHANNELS_CLAMPED_MAX;
        status = sulfur_audio_graph_create_convolver(graph,&entry->node);
        if (status == SULFUR_STATUS_SUCCESS && processor->impulse_replaced) {
            status = sulfur_audio_node_set_convolver(entry->node,processor->impulse,processor->normalize);
            break;
        }
        if (status != SULFUR_STATUS_SUCCESS || processor->sample_count == 0) break;
        const sulfur_audio_buffer_view view = {
            .format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,.layout = SULFUR_AUDIO_PLANAR,
                .sample_rate = runtime->root->audio->config.sample_rate,.channel_count = 1,
                .channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}},
            .frames = processor->sample_count,.planes = {processor->samples},
        };
        sulfur_audio_resource *impulse = NULL;
        status = sulfur_audio_resource_create(&view,&impulse);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_audio_node_set_convolver(entry->node,impulse,processor->normalize);
        sulfur_audio_resource_destroy(impulse);
        break;
    }
    case SULFUR_AUDIO_NODE_COMPRESSOR:
        status = sulfur_audio_graph_create_compressor(graph,&entry->node);
        for (size_t i = 0; i < sizeof(compressor_parameters)/sizeof(*compressor_parameters) &&
            status == SULFUR_STATUS_SUCCESS; ++i)
            status = sulfur_audio_node_set_param(entry->node,compressor_parameters[i],processor->dynamics[i]);
        if (channels.mode == SULFUR_AUDIO_CHANNELS_MAX) channels.mode = SULFUR_AUDIO_CHANNELS_CLAMPED_MAX;
        break;
    case SULFUR_AUDIO_NODE_WAVESHAPER:
        status = sulfur_audio_graph_create_waveshaper(graph,&entry->node);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_audio_node_set_waveshaper_curve(entry->node,processor->samples,processor->sample_count);
        if (status == SULFUR_STATUS_SUCCESS && processor->oversample > 1)
            status = sulfur_audio_node_set_waveshaper_oversample(entry->node,processor->oversample);
        break;
    case SULFUR_AUDIO_NODE_ANALYSER:
        status = sulfur_audio_graph_create_analyser(graph,&entry->node);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_node_set_analyser(entry->node,&processor->analyser);
        break;
    case SULFUR_AUDIO_NODE_CHANNEL_MERGER:
        entry->channels = processor->input_count != 0 ? processor->input_count : 1;
        status = sulfur_audio_graph_create_merger(graph,entry->channels,&entry->node);
        channels.channel_count = 1;
        channels.mode = SULFUR_AUDIO_CHANNELS_EXPLICIT;
        break;
    case SULFUR_AUDIO_NODE_CHANNEL_SPLITTER:
        entry->channels = processor->output_count != 0 ? processor->output_count : capacity;
        status = sulfur_audio_graph_create_splitter(graph,entry->channels,&entry->node);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_graph_create_gain(graph,&entry->gain);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_node_connect(entry->gain,0,entry->node,0);
        entry->input = entry->gain;
        break;
    case SULFUR_AUDIO_NODE_CHANNEL_SELECTOR:
        entry->channels = 1;
        status = sulfur_audio_graph_create_selector(graph,processor->selected_channel < capacity ?
            processor->selected_channel : capacity-1,&entry->node);
        break;
    default:
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (entry->input == NULL) entry->input = entry->node;
    status = sulfur_audio_node_set_channel_config(entry->input,&channels);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    entry->output = entry->node;
    if (processor->kind == SULFUR_AUDIO_NODE_GAIN) entry->gain = entry->node;
    else if (processor->kind != SULFUR_AUDIO_NODE_CHANNEL_SPLITTER && processor->kind != SULFUR_AUDIO_NODE_BIQUAD) {
        status = sulfur_audio_graph_create_gain(graph,&entry->gain);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_node_connect(entry->node,0,entry->gain,0);
        entry->output = entry->gain;
    }
    return status;
}

static sulfur_status compile_audio_node(sulfur_x3d_runtime *runtime,struct x3d_runtime_voice *voice,uint32_t occurrence,
    struct x3d_graph_node **result);

static sulfur_status connect_splitter_outputs(sulfur_x3d_runtime *runtime,struct x3d_runtime_voice *voice,
    struct x3d_graph_node *entry)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    for (uint32_t i = 0; i < runtime->model->sound_count; ++i) {
        const struct x3d_sound *split = &runtime->sounds[i];
        const struct x3d_audio_processor *processor = &split->processor;
        for (uint32_t port = 0; port < processor->output_count; ++port) {
            if (processor->outputs[port] + runtime->mapping.definition != entry->definition) continue;
            const uint32_t occurrence = sulfur_scene_next_occurrence(asset,
                split->definition + runtime->mapping.definition,UINT32_MAX);
            if (occurrence == UINT32_MAX) continue;
            struct x3d_graph_node *upstream;
            sulfur_status status = compile_audio_node(runtime,voice,occurrence,&upstream);
            if (status == SULFUR_STATUS_SUCCESS && upstream->node != NULL)
                status = sulfur_audio_node_connect(upstream->node,port,entry->input,0);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status connect_audio_input(const sulfur_x3d_runtime *runtime,sulfur_audio_graph *graph,
    const struct x3d_graph_node *from,sulfur_audio_node *to,uint32_t port)
{
    if (from->output == NULL) return SULFUR_STATUS_SUCCESS;
    if (from->group != UINT32_MAX &&
        runtime->sounds[from->group].processor.kind == SULFUR_AUDIO_NODE_CHANNEL_SPLITTER) {
        sulfur_audio_node *merger;
        sulfur_status status = sulfur_audio_graph_create_merger(graph,from->channels,&merger);
        for (uint32_t channel = 0; channel < from->channels && status == SULFUR_STATUS_SUCCESS; ++channel)
            status = sulfur_audio_node_connect(from->node,channel,merger,channel);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        return sulfur_audio_node_connect(merger,0,to,port);
    }
    return sulfur_audio_node_connect(from->output,0,to,port);
}

static sulfur_status compile_audio_node(sulfur_x3d_runtime *runtime,struct x3d_runtime_voice *voice,uint32_t occurrence,
    struct x3d_graph_node **result)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    struct x3d_runtime_graph *graph = voice->processing;
    uint32_t definition;
    sulfur_status status = sulfur_scene_get_occurrence_definition(asset,occurrence,&definition);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    for (uint32_t i = 0; i < graph->count; ++i) {
        if (graph->nodes[i].definition != definition) continue;
        *result = &graph->nodes[i];
        return graph->nodes[i].node == NULL && graph->nodes[i].compiling ? SULFUR_STATUS_INVALID_ARGUMENT : SULFUR_STATUS_SUCCESS;
    }
    if (graph->count == X3D_AUDIO_GRAPH_NODES) return SULFUR_STATUS_INVALID_RANGE;
    struct x3d_graph_node *entry = &graph->nodes[graph->count++];
    *entry = (struct x3d_graph_node){.definition = definition,.occurrence = occurrence,
        .group = runtime_sound(runtime,definition),.compiling = true,.channels = 1};
    const uint32_t clip = runtime_clip(runtime,definition);
    if (clip != UINT32_MAX) {
        entry->source = calloc(1,sizeof(*entry->source));
        if (entry->source == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        status = prepare_audio_input(runtime,clip,occurrence,entry->source);
        if (status == SULFUR_STATUS_SUCCESS && entry->source->sound != NULL) {
            sulfur_audio_format format;
            status = sulfur_audio_sound_get_format(entry->source->sound,&format);
            if (status == SULFUR_STATUS_SUCCESS)
                status = sulfur_audio_sound_set_gain(entry->source->sound,runtime->clips[clip].gain);
            if (status == SULFUR_STATUS_SUCCESS)
                status = sulfur_audio_graph_create_sound(voice->graph,entry->source->sound,&entry->node);
            if (status == SULFUR_STATUS_SUCCESS) {
                entry->channels = format.channel_count;
                entry->output = entry->node;
            }
        }
    } else if (entry->group != UINT32_MAX) {
        const struct x3d_audio_processor *processor = &runtime->sounds[entry->group].processor;
        status = create_audio_processor(runtime,voice,entry,processor);
        const bool merger = processor->kind == SULFUR_AUDIO_NODE_CHANNEL_MERGER;
        uint32_t port = 0, widest = 1;
        for (uint32_t child = sulfur_scene_next_child(asset,occurrence,UINT32_MAX);
             child != UINT32_MAX && status == SULFUR_STATUS_SUCCESS;
             child = sulfur_scene_next_child(asset,occurrence,child)) {
            uint32_t child_definition;
            status = sulfur_scene_get_occurrence_definition(asset,child,&child_definition);
            if (status != SULFUR_STATUS_SUCCESS) break;
            bool output = false;
            for (uint32_t j = 0; j < processor->output_count; ++j)
                output |= processor->outputs[j]+runtime->mapping.definition == child_definition;
            if (output) continue;
            struct x3d_graph_node *input;
            status = compile_audio_node(runtime,voice,child,&input);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = connect_audio_input(runtime,voice->graph,input,entry->input,port);
                if (input->channels > widest) widest = input->channels;
            }
            if (merger) ++port;
        }
        for (uint32_t j = 0; j < processor->feedback_count && status == SULFUR_STATUS_SUCCESS; ++j) {
            uint32_t input_definition = processor->feedback_inputs[j]+runtime->mapping.definition;
            uint32_t target = sulfur_scene_next_occurrence(asset,input_definition,UINT32_MAX);
            if (target == UINT32_MAX) continue;
            struct x3d_graph_node *input;
            status = compile_audio_node(runtime,voice,target,&input);
            if (status == SULFUR_STATUS_SUCCESS)
                status = connect_audio_input(runtime,voice->graph,input,entry->input,merger ? port++ : 0);
        }
        if (status == SULFUR_STATUS_SUCCESS) status = connect_splitter_outputs(runtime,voice,entry);
        if (processor->kind == SULFUR_AUDIO_NODE_CHANNEL_SPLITTER && processor->output_count == 0) {
            entry->channels = widest;
        } else if (audio_processor_timed(processor->kind)) {
            const sulfur_audio_channel_config *config = &processor->channels;
            entry->channels = config->mode == SULFUR_AUDIO_CHANNELS_EXPLICIT ||
                (config->mode == SULFUR_AUDIO_CHANNELS_CLAMPED_MAX && widest > config->channel_count) ?
                config->channel_count : widest;
        }
    }
    entry->compiling = false;
    *result = entry;
    return status;
}

static uint32_t audio_graph_capacity(const sulfur_x3d_runtime *runtime,uint32_t channels)
{
    uint32_t capacity = channels > 8 ? channels : 8;
    for (uint32_t i = 0; i < runtime->model->audio_clip_count; ++i) {
        const struct x3d_audio_clip *clip = &runtime->model->audio_clips[i];
        sulfur_audio_buffer_view view;
        if (clip->resource != NULL && sulfur_audio_resource_get_view(clip->resource,&view) == SULFUR_STATUS_SUCCESS &&
            view.format.channel_count > capacity) capacity = view.format.channel_count;
        if ((clip->kind == AUDIO_MICROPHONE && runtime->root->audio->config.capture != NULL) ||
            (clip->kind == AUDIO_STREAM && runtime->root->audio->config.resolve_stream != NULL))
            capacity = SULFUR_AUDIO_MAX_CHANNELS;
    }
    for (uint32_t i = 0; i < runtime->model->sound_count; ++i) {
        const struct x3d_audio_processor *processor = &runtime->sounds[i].processor;
        if (processor->output_count > capacity) capacity = processor->output_count;
        if (processor->kind == SULFUR_AUDIO_NODE_CHANNEL_MERGER && processor->input_count > capacity)
            capacity = processor->input_count;
    }
    return capacity;
}

static sulfur_status generate_audio_graph(void *user,uint64_t frame,const sulfur_audio_buffer_view *destination,
    size_t *frames_generated)
{
    const struct x3d_runtime_graph *processing = user;
    if (frame > UINT64_MAX-processing->frame_origin) return SULFUR_STATUS_INVALID_RANGE;
    return sulfur_audio_graph_generate(processing->graph,processing->frame_origin+frame,destination,frames_generated);
}

static sulfur_status prepare_audio_graph(sulfur_x3d_runtime *runtime,uint32_t occurrence,struct x3d_runtime_voice *voice)
{
    uint32_t emitter;
    *voice = (struct x3d_runtime_voice){.clip = UINT32_MAX};
    const bool output = audio_output_owner(runtime,occurrence,voice,&emitter);
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    uint32_t definition;
    sulfur_status status = sulfur_scene_get_occurrence_definition(asset,occurrence,&definition);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const uint32_t group = runtime_sound(runtime,definition);
    const struct x3d_sound *node = &runtime->sounds[group];
    if (!output && !node->stream_destination) return SULFUR_STATUS_SUCCESS;
    sulfur_audio_graph_desc desc = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,.layout = SULFUR_AUDIO_PLANAR,
        .sample_rate = runtime->root->audio->config.sample_rate},
        .node_capacity = X3D_AUDIO_GRAPH_NODES*3,.connection_capacity = X3D_AUDIO_GRAPH_NODES*8};
    if (node->stream_destination) {
        struct x3d_runtime_audio *audio = runtime->root->audio;
        size_t writable;
        if (audio->config.resolve_stream == NULL ||
            audio->config.resolve_stream(audio->config.stream_user,true,node->device,
                (const char *const *)node->identifiers.values,node->identifiers.count,&voice->stream) != SULFUR_STATUS_SUCCESS ||
            sulfur_audio_stream_writable(voice->stream,&writable) != SULFUR_STATUS_SUCCESS) {
            audio_runtime_diagnostic(runtime,node->definition,"streamIdentifier","The host did not supply a writable audio stream",
                SULFUR_X3D_DIAGNOSTIC_DEPENDENCY);
            return SULFUR_STATUS_SUCCESS;
        }
        status = sulfur_audio_stream_get_format(voice->stream,&desc.format);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (desc.format.sample_rate != audio->config.sample_rate) {
            audio_runtime_diagnostic(runtime,node->definition,"streamIdentifier","The output stream sample rate differs from the X3D Audio graph",
                SULFUR_X3D_DIAGNOSTIC_DEPENDENCY);
            return SULFUR_STATUS_SUCCESS;
        }
        voice->stream_frame = audio_frame(audio,runtime->root->time);
        status = sulfur_audio_buffer_create(&desc.format,SULFUR_AUDIO_GRAPH_BLOCK_FRAMES,&voice->stream_buffer);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    } else {
        sulfur_audio_layout layout;
        bool available;
        status = validate_audio_output(runtime,voice,&layout,&available);
        if (status != SULFUR_STATUS_SUCCESS || !available) return status;
        if (voice->source != UINT32_MAX && runtime->sounds[voice->source].emitter.spatialize) {
            status = sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_MONO,&layout);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        desc.format.channel_count = layout.speaker_count;
        for (uint32_t i = 0; i < layout.speaker_count; ++i) desc.format.channels[i] = layout.speakers[i].channel;
    }
    desc.channel_capacity = audio_graph_capacity(runtime,desc.format.channel_count);
    voice->processing = calloc(1,sizeof(*voice->processing));
    if (voice->processing == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    voice->processing->channel_capacity = desc.channel_capacity;
    status = sulfur_audio_graph_create(&desc,&voice->graph);
    struct x3d_graph_node *root;
    if (status == SULFUR_STATUS_SUCCESS) status = compile_audio_node(runtime,voice,occurrence,&root);
    sulfur_audio_node *sink;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_graph_get_output(voice->graph,&sink);
    if (status == SULFUR_STATUS_SUCCESS && node->stream_destination) {
        const sulfur_audio_channel_config channels = {.channel_count = desc.format.channel_count,
            .mode = SULFUR_AUDIO_CHANNELS_EXPLICIT,.interpretation = node->processor.channels.interpretation};
        status = sulfur_audio_node_set_channel_config(sink,&channels);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const struct x3d_audio_processor *processor = &runtime->sounds[root->group].processor;
        if (processor->output_count != 0) {
            const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
            for (uint32_t i = 0; i < processor->output_count && status == SULFUR_STATUS_SUCCESS; ++i) {
                const uint32_t target = sulfur_scene_next_occurrence(asset,
                    processor->outputs[i]+runtime->mapping.definition,UINT32_MAX);
                if (target == UINT32_MAX) continue;
                struct x3d_graph_node *out;
                status = compile_audio_node(runtime,voice,target,&out);
                if (status == SULFUR_STATUS_SUCCESS) status = connect_audio_input(runtime,voice->graph,out,sink,0);
            }
        } else status = connect_audio_input(runtime,voice->graph,root,sink,0);
    }
    if (node->stream_destination) {
        if (status == SULFUR_STATUS_SUCCESS) root->channels = desc.format.channel_count;
        return status;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        voice->processing->graph = voice->graph;
        voice->processing->frame_origin = audio_frame(runtime->root->audio,runtime->root->time);
        status = sulfur_audio_sound_create_generator(&desc.format,generate_audio_graph,voice->processing,&voice->sound);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_sound_start(voice->sound,voice->processing->frame_origin);
    if (status == SULFUR_STATUS_SUCCESS) status = attach_audio_output(runtime,emitter,voice);
    return status;
}

static void audio_capacity_diagnostic(sulfur_x3d_runtime *runtime)
{
    struct x3d_runtime_audio *audio = runtime->root->audio;
    if (audio->capacity_reported) return;
    sulfur_x3d_document_diagnostic diagnostic;
    conversion_diagnostic(&diagnostic,SULFUR_X3D_DIAGNOSTIC_LIMIT,NULL,NULL,
        "More audio outputs than the runtime or renderer can hold");
    snprintf(diagnostic.node,sizeof(diagnostic.node),"Sound");
    record_runtime_diagnostic(runtime->root,&diagnostic);
    audio->capacity_reported = true;
}

struct x3d_voice_candidate {
    uint32_t definition, index, occurrence;
    float priority, intensity;
    double start;
    bool processed, active, stream;
};

static int compare_voice_priority(const void *left,const void *right)
{
    const struct x3d_voice_candidate *a = left, *b = right;
    if (a->stream != b->stream) return a->stream ? -1 : 1;
    if (a->active != b->active) return a->active ? -1 : 1;
    if (a->priority != b->priority) return a->priority > b->priority ? -1 : 1;
    if (a->priority > 0.5f && a->start != b->start) return a->start > b->start ? -1 : 1;
    if (a->intensity != b->intensity) return a->intensity > b->intensity ? -1 : 1;
    return (a->occurrence > b->occurrence) - (a->occurrence < b->occurrence);
}

static struct x3d_voice_candidate rank_voice(const sulfur_x3d_runtime *runtime,uint32_t index,
    uint32_t occurrence,uint32_t definition,bool processed,const sulfur_audio_listener *listener)
{
    struct x3d_voice_candidate candidate = {.definition = definition,.index = index,.occurrence = occurrence,
        .processed = processed,.active = true};
    struct x3d_runtime_voice owner = {.clip = processed ? UINT32_MAX : index};
    uint32_t emitter;
    if (!audio_output_owner(runtime,occurrence,&owner,&emitter)) return candidate;
    if (owner.destination != UINT32_MAX) candidate.active = runtime->sounds[owner.destination].enabled;
    if (owner.source != UINT32_MAX) {
        const struct x3d_sound *source = &runtime->sounds[owner.source];
        candidate.priority = source->priority;
        candidate.active = candidate.active && source->enabled;
        const sulfur_scene_audio_emitter properties = sound_emitter(runtime,&owner);
        sulfur_audio_sound_spatial spatial;
        bool visible;
        if (sulfur_scene_audio_emitter_spatial(runtime->root->audio->bridge,emitter,&properties,
            &spatial,&visible) == SULFUR_STATUS_SUCCESS) {
            float attenuation = 1.f;
            if (spatial.spatialize) (void)sulfur_audio_listener_attenuation(listener,&spatial,&attenuation);
            candidate.active = candidate.active && visible;
            candidate.intensity = source->intensity*attenuation;
        }
    }
    uint32_t sensor;
    sulfur_time_sensor_state state;
    if (sulfur_time_sensor_find(runtime->instance,occurrence,&sensor) == SULFUR_STATUS_SUCCESS &&
        sulfur_time_sensor_get(runtime->instance,sensor,&state) == SULFUR_STATUS_SUCCESS) {
        candidate.active = candidate.active && state.active && !state.paused;
        candidate.start = state.inputs.start_time;
    }
    return candidate;
}

static sulfur_status prepare_voices(sulfur_x3d_runtime *runtime,const sulfur_audio_listener *listener)
{
    const sulfur_x3d *model = runtime->model;
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    struct x3d_voice_candidate *candidates = NULL;
    size_t count = 0, allocated = 0, streams = 0;
    const size_t capacity = runtime->root->audio->voice_capacity;
    const uint32_t definitions = model->audio_clip_count + model->sound_count;
    for (uint32_t i = 0; i < definitions; ++i) {
        const bool processed = i >= model->audio_clip_count;
        const uint32_t index = processed ? i-model->audio_clip_count : i;
        uint32_t definition;
        if (processed) {
            if (model->sounds[index].processor.kind == 0) continue;
            definition = model->sounds[index].definition;
        } else {
            const struct x3d_audio_clip *source = runtime_audio_clip(runtime,index);
            if (source->kind == AUDIO_LISTENER || (source->kind <= AUDIO_BUFFER && !audio_clip_loaded(source))) continue;
            definition = source->definition;
        }
        definition += runtime->mapping.definition;
        for (uint32_t o = sulfur_scene_next_occurrence(asset,definition,UINT32_MAX); o != UINT32_MAX;
            o = sulfur_scene_next_occurrence(asset,definition,o)) {
            struct x3d_runtime_voice owner;
            uint32_t emitter;
            if ((!processed || !model->sounds[index].stream_destination) &&
                !audio_output_owner(runtime,o,&owner,&emitter)) continue;
            if (count == allocated) {
                const size_t next_size = allocated == 0 ? 16 : 2*allocated;
                struct x3d_voice_candidate *next = realloc(candidates,next_size*sizeof(*next));
                if (next == NULL) {
                    free(candidates);
                    return SULFUR_STATUS_ALLOCATION_FAILED;
                }
                allocated = next_size;
                candidates = next;
            }
            const bool stream = processed && model->sounds[index].stream_destination;
            candidates[count++] = (struct x3d_voice_candidate){.definition = definition,.index = index,
                .occurrence = o,.processed = processed,.stream = stream};
            if (stream) ++streams;
        }
    }
    runtime->priority_saturated = count-streams > capacity;
    if (runtime->priority_saturated) {
        audio_capacity_diagnostic(runtime);
        for (size_t i = 0; i < count; ++i) {
            struct x3d_voice_candidate *entry = &candidates[i];
            if (entry->stream) continue;
            *entry = rank_voice(runtime,entry->index,entry->occurrence,entry->definition,entry->processed,listener);
        }
        qsort(candidates,count,sizeof(*candidates),compare_voice_priority);
    }
    const size_t selected = runtime->priority_saturated ? capacity+streams : count;
    if (selected == 0) {
        free(candidates);
        runtime->voices_prepared = true;
        return SULFUR_STATUS_SUCCESS;
    }
    if (runtime->voices_prepared && runtime->voice_count == selected) {
        bool unchanged = true;
        for (size_t i = 0; i < selected && unchanged; ++i)
            unchanged = runtime->voices[i].occurrence == candidates[i].occurrence;
        if (unchanged) {
            free(candidates);
            return SULFUR_STATUS_SUCCESS;
        }
    }
    struct x3d_runtime_voice *voices = calloc(selected,sizeof(*voices));
    if (voices == NULL) {
        free(candidates);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0; i < runtime->voice_count; ++i) {
        struct x3d_runtime_voice *voice = &runtime->voices[i];
        bool kept = false;
        for (size_t j = 0; j < selected && !kept; ++j) {
            if (candidates[j].occurrence == voice->occurrence) {
                voices[j] = *voice;
                kept = true;
            }
        }
        if (!kept) destroy_audio_voice(runtime,voice);
    }
    free(runtime->voices);
    runtime->voices = voices;
    runtime->voice_count = 0;
    runtime->voices_prepared = true;
    runtime->voice_revision = sulfur_scene_instance_structure_revision(runtime->instance);
    sulfur_status result = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0; i < selected; ++i) {
        struct x3d_runtime_voice *voice = &voices[i];
        const struct x3d_voice_candidate *candidate = &candidates[i];
        if (voice->sound == NULL && voice->graph == NULL && result == SULFUR_STATUS_SUCCESS) {
            sulfur_status status = candidate->processed ? prepare_audio_graph(runtime,candidate->occurrence,voice) :
                prepare_voice(runtime,candidate->index,candidate->occurrence,voice);
            if (status != SULFUR_STATUS_SUCCESS) {
                destroy_audio_voice(runtime,voice);
                *voice = (struct x3d_runtime_voice){0};
                if (candidate->processed && (status == SULFUR_STATUS_INVALID_RANGE ||
                    status == SULFUR_STATUS_INVALID_ARGUMENT || status == SULFUR_STATUS_UNSUPPORTED)) {
                    audio_runtime_diagnostic(runtime,candidate->definition-runtime->mapping.definition,"children",
                        "Audio graph has an invalid, cyclic, or oversized processing branch",
                SULFUR_X3D_DIAGNOSTIC_STRUCTURE);
                } else if (status == SULFUR_STATUS_RESOURCE_BUSY) {
                    audio_capacity_diagnostic(runtime);
                } else result = status;
            }
        }
        if (voice->sound != NULL || (voice->stream != NULL && voice->graph != NULL)) {
            voice->occurrence = candidate->occurrence;
            voices[runtime->voice_count++] = *voice;
        }
    }
    free(candidates);
    if (result != SULFUR_STATUS_SUCCESS) release_voices(runtime);
    return result;
}

static sulfur_status step_audio_input(sulfur_x3d_runtime *runtime,struct x3d_runtime_voice *voice,double time,uint64_t frame)
{
    sulfur_time_sensor_state state;
    sulfur_status status = sulfur_time_sensor_get(runtime->instance,voice->sensor,&state);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (state.active && !voice->active && voice->decoder != NULL) status = restart_streamed_voice(voice);
    if (status == SULFUR_STATUS_SUCCESS && state.active != voice->active)
        status = state.active ? sulfur_audio_sound_start(voice->sound,frame) : sulfur_audio_sound_stop(voice->sound,frame);
    const bool paused = state.active && state.paused;
    if (status == SULFUR_STATUS_SUCCESS && paused != voice->paused)
        status = paused ? sulfur_audio_sound_pause(voice->sound,frame) : sulfur_audio_sound_resume(voice->sound,frame);
    if (status == SULFUR_STATUS_SUCCESS) {
        voice->active = state.active;
        voice->paused = paused;
        if (voice->decoder != NULL) status = feed_voice(voice,runtime->clips[voice->clip].loop);
    }
    if (status == SULFUR_STATUS_SUCCESS && !voice->stream_channels_announced &&
        runtime->model->audio_clips[voice->clip].kind == AUDIO_STREAM) {
        const uint32_t definition = runtime->model->audio_clips[voice->clip].definition+runtime->mapping.definition;
        sulfur_audio_format format;
        status = sulfur_audio_sound_get_format(voice->sound,&format);
        for (uint32_t i = 0; i < runtime->model->node_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            if (runtime->model->route_nodes[i].definition != definition) continue;
            status = emit_route_field(runtime,i,"channelCount",time,
                &(const struct x3d_event_value){.count = 1,.scalar = {format.channel_count}});
            break;
        }
        if (status == SULFUR_STATUS_SUCCESS) voice->stream_channels_announced = true;
    }
    return status;
}

static sulfur_status step_audio_processor(sulfur_x3d_runtime *runtime,const struct x3d_runtime_graph *graph,
    struct x3d_graph_node *entry,double time,uint64_t frame)
{
    const struct x3d_sound *sound = &runtime->sounds[entry->group];
    const struct x3d_audio_processor *processor = &sound->processor;
    const bool timed = !sound->stream_destination && audio_processor_timed(processor->kind);
    bool active = sound->enabled;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (timed) {
        uint32_t sensor;
        sulfur_time_sensor_state state;
        status = sulfur_time_sensor_find(runtime->instance,entry->occurrence,&sensor);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_time_sensor_get(runtime->instance,sensor,&state);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        active = active && state.active && !state.paused;
    }
    if ((!entry->controls_set || active != entry->processing) &&
        (timed && processor->kind != SULFUR_AUDIO_NODE_GAIN)) {
        status = sulfur_audio_node_set_bypass(entry->node,!active);
    }
    float gain = active ? processor->gain : sound->stream_destination ? 0.f : 1.f;
    if (processor->kind == SULFUR_AUDIO_NODE_CHANNEL_SELECTOR &&
        processor->selected_channel >= graph->channel_capacity) gain = 0;
    if (status == SULFUR_STATUS_SUCCESS && entry->gain != NULL && (!entry->controls_set || gain != entry->applied_gain)) {
        status = entry->controls_set ? sulfur_audio_node_set_param_at(entry->gain,SULFUR_AUDIO_PARAM_GAIN,gain,frame) :
            sulfur_audio_node_set_param(entry->gain,SULFUR_AUDIO_PARAM_GAIN,gain);
    }
    if (status == SULFUR_STATUS_SUCCESS && processor->kind == SULFUR_AUDIO_NODE_COMPRESSOR) {
        float reduction;
        status = sulfur_audio_node_compressor_reduction(entry->node,&reduction);
        if (status == SULFUR_STATUS_SUCCESS && (!entry->controls_set || reduction != entry->reduction)) {
            for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
                if (runtime->model->route_nodes[i].definition == entry->definition) {
                    status = emit_route_field(runtime,i,"reduction",time,
                        &(const struct x3d_event_value){.count = 1,.scalar = {reduction}});
                    break;
                }
            }
            entry->reduction = reduction;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && !entry->controls_set) {
        for (uint32_t i = 0; i < runtime->model->node_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            if (runtime->model->route_nodes[i].definition != entry->definition) continue;
            status = emit_route_field(runtime,i,"channelCount",time,
                &(const struct x3d_event_value){.count = 1,.scalar = {entry->channels}});
            if (status == SULFUR_STATUS_SUCCESS && processor->kind == SULFUR_AUDIO_NODE_GAIN)
                status = emit_route_field(runtime,i,"tailTime",time,
                    &(const struct x3d_event_value){.count = 1,.scalar = {0}});
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        entry->controls_set = true;
        entry->processing = active;
        entry->applied_gain = gain;
    }
    return status;
}

static sulfur_status update_voices(sulfur_x3d_runtime *runtime,double time,const sulfur_audio_listener *listener)
{
    if (runtime->voices != NULL && (!runtime->voices_prepared ||
        runtime->voice_revision != sulfur_scene_instance_structure_revision(runtime->instance))) release_voices(runtime);
    sulfur_status status = runtime->voices_prepared && !runtime->priority_saturated ? SULFUR_STATUS_SUCCESS :
        prepare_voices(runtime,listener);
    const uint64_t frame = audio_frame(runtime->root->audio,time);
    for (uint32_t i = 0; i < runtime->voice_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        struct x3d_runtime_voice *voice = &runtime->voices[i];
        if (voice->processing == NULL) {
            status = step_audio_input(runtime,voice,time,frame);
        } else {
            struct x3d_runtime_graph *graph = voice->processing;
            for (uint32_t j = 0; j < graph->count && status == SULFUR_STATUS_SUCCESS; ++j) {
                struct x3d_graph_node *entry = &graph->nodes[j];
                if (entry->source != NULL && entry->source->sound != NULL)
                    status = step_audio_input(runtime,entry->source,time,frame);
                else if (entry->group != UINT32_MAX) status = step_audio_processor(runtime,graph,entry,time,frame);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && voice->element != NULL) {
            const sulfur_scene_audio_emitter emitter = sound_emitter(runtime,voice);
            struct x3d_runtime_audio *audio = runtime->root->audio;
            for (size_t output = 0; output < audio->output_count && status == SULFUR_STATUS_SUCCESS; ++output) {
                struct x3d_audio_output *target = &audio->outputs[output];
                const bool doppler = emitter.spatialize && (target->doppler ||
                    (voice->source != UINT32_MAX && runtime->sounds[voice->source].doppler));
                if (doppler) {
                    sulfur_audio_motion motion;
                    bool enabled;
                    status = sulfur_audio_renderer_get_motion(target->renderer,&motion,&enabled);
                    if (status == SULFUR_STATUS_SUCCESS && !enabled) {
                        motion = sulfur_audio_motion_default();
                        motion.speed_of_sound /= sulfur_scene_instance_get_asset(runtime->instance)->unit_meters;
                        status = sulfur_audio_renderer_enable_motion(target->renderer,&motion);
                        target->motion_owned = status == SULFUR_STATUS_SUCCESS;
                    }
                }
                if (status == SULFUR_STATUS_SUCCESS)
                    status = sulfur_audio_renderer_set_element_motion(target->renderer,voice->element,doppler);
                if (status == SULFUR_STATUS_SUCCESS)
                    status = sulfur_scene_audio_set_emitter(target->bridge,voice->element,&emitter);
            }
        }
    }
    for (uint32_t i = 0; i < runtime->inline_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) status = update_voices(mounted,time,listener);
    }
    return status;
}

static sulfur_status authored_audio_listener(sulfur_x3d_runtime *runtime,const sulfur_x3d_node_ref *target,
    sulfur_scene_camera_pose *pose,const struct x3d_runtime_clip **found)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    for (uint32_t i = 0; i < runtime->model->audio_clip_count; ++i) {
        const struct x3d_audio_clip *clip = &runtime->model->audio_clips[i];
        if (clip->kind != AUDIO_LISTENER) continue;
        const uint32_t definition = clip->definition + runtime->mapping.definition;
        const struct x3d_runtime_audio *audio = runtime->root->audio;
        if (target != NULL || audio->output_count > 1) {
            bool selected = false;
            for (uint32_t j = 0; j < runtime->model->node_count && !selected; ++j) {
                const struct x3d_route_node *node = &runtime->model->route_nodes[j];
                if (node->definition != definition) continue;
                const uint32_t scope = node->scope+runtime->scope_base;
                if (target != NULL) {
                    selected = scope == target->scope && node->source == target->source_node;
                } else for (size_t k = 1; k < audio->output_count && !selected; ++k) {
                    const sulfur_x3d_node_ref other = audio->outputs[k].node;
                    selected = scope == other.scope && node->source == other.source_node;
                }
            }
            if (selected != (target != NULL)) continue;
        }
        for (uint32_t occurrence = sulfur_scene_next_occurrence(asset,definition,UINT32_MAX); occurrence != UINT32_MAX;
             occurrence = sulfur_scene_next_occurrence(asset,definition,occurrence)) {
            uint32_t sensor;
            bool visible;
            sulfur_time_sensor_state state;
            if (sulfur_time_sensor_find(runtime->instance,occurrence,&sensor) != SULFUR_STATUS_SUCCESS ||
                sulfur_time_sensor_get(runtime->instance,sensor,&state) != SULFUR_STATUS_SUCCESS ||
                sulfur_scene_instance_get_visible(runtime->instance,occurrence,&visible) != SULFUR_STATUS_SUCCESS ||
                !visible || !state.active || state.paused) continue;
            const struct x3d_runtime_clip *listener = &runtime->clips[i];
            *found = listener;
            if (listener->track_view) return SULFUR_STATUS_SUCCESS;
            sulfur_mat4d world;
            sulfur_quatd orientation;
            sulfur_status status = sulfur_scene_instance_get_world_f64(runtime->instance,occurrence,&world,NULL);
            if (status == SULFUR_STATUS_SUCCESS)
                status = sulfur_transform_point_f64(world,listener->position,&pose->origin);
            if (status == SULFUR_STATUS_SUCCESS)
                status = sulfur_scene_instance_get_world_rotation(runtime->instance,occurrence,&orientation);
            if (status == SULFUR_STATUS_SUCCESS)
                pose->orientation = sulfur_quatd_mul(orientation,listener->orientation);
            return status;
        }
    }
    for (uint32_t i = 0; i < runtime->inline_count && !*found; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) {
            const sulfur_status status = authored_audio_listener(mounted,target,pose,found);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status bind_acoustic_appearance(sulfur_x3d_runtime *runtime,sulfur_scene_acoustic_geometry **geometry)
{
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        const struct x3d_route_node *node = &runtime->model->route_nodes[i];
        const struct x3d_runtime_node *state = &runtime->nodes[i];
        if (node->kind != ROUTE_ACOUSTIC || node->target_count == 0 || !active_scope(runtime,node->scope)) continue;
        const bool enabled = state->acoustic_edited ? state->acoustic_enabled : node->binding->acoustic_enabled;
        if (!enabled) continue;
        sulfur_audio_acoustic_material material;
        const float *coefficients = state->acoustic_edited ? state->acoustic_coefficients : node->binding->acoustic_coefficients;
        sulfur_status status = sulfur_audio_acoustic_material_from_coefficients(coefficients[0],coefficients[1],
            coefficients[2],coefficients[3],&material);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (*geometry == NULL) {
            sulfur_audio_acoustic_material transparent = {0};
            for (uint32_t band = 0; band < SULFUR_AUDIO_ACOUSTIC_BANDS; ++band)
                transparent.absorption[band] = transparent.transmission[band] = 1.f;
            status = sulfur_scene_acoustic_geometry_create(runtime->instance,&transparent,geometry);
        }
        for (uint32_t j = 0; j < node->target_count && status == SULFUR_STATUS_SUCCESS; ++j)
            status = sulfur_scene_acoustic_geometry_set_definition_material(*geometry,node->targets[j],&material);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) {
            const sulfur_status status = bind_acoustic_appearance(mounted,geometry);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status acoustic_room_reverb(const sulfur_scene_instance *instance,
    const sulfur_scene_acoustic_geometry *geometry,sulfur_audio_reverb_desc *reverb)
{
    *reverb = (sulfur_audio_reverb_desc){0};
    if (geometry == NULL) return SULFUR_STATUS_SUCCESS;
    const size_t capacity = (size_t)sulfur_scene_instance_get_asset(instance)->material_count+1;
    sulfur_audio_acoustic_surface *surfaces = calloc(capacity,sizeof(*surfaces));
    if (surfaces == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_scene_acoustic_room room;
    sulfur_status status = sulfur_scene_acoustic_geometry_room(geometry,surfaces,capacity,&room);
    if (status == SULFUR_STATUS_SUCCESS && room.volume > 0 && room.area > 0) {
        double reflected = 0;
        for (size_t i = 0; i < room.surface_count; ++i) {
            for (uint32_t band = 0; band < SULFUR_AUDIO_ACOUSTIC_BANDS; ++band)
                reflected += surfaces[i].area*(1.0-surfaces[i].material.absorption[band]);
        }
        if (reflected > 0) {
            double decay[SULFUR_AUDIO_ACOUSTIC_BANDS];
            status = sulfur_audio_acoustic_reverberation_time(surfaces,room.surface_count,room.volume,
                SULFUR_AUDIO_REVERBERATION_EYRING,decay);
            if (status == SULFUR_STATUS_SUCCESS) {
                for (uint32_t band = 0; band < SULFUR_AUDIO_ACOUSTIC_BANDS; ++band)
                    if (decay[band] <= 0.0) decay[band] = 0.001;
                status = sulfur_audio_reverb_desc_from_room(decay,room.volume,reverb);
            }
            if (status == SULFUR_STATUS_SUCCESS)
                reverb->wet *= (float)sqrt(fmin(1.0,reflected/(room.area*SULFUR_AUDIO_ACOUSTIC_BANDS)));
        }
    }
    free(surfaces);
    return status;
}

static sulfur_status update_audio(sulfur_x3d_runtime *runtime)
{
    sulfur_scene_camera_pose pose;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    struct x3d_runtime_audio *audio = runtime->audio;
    const uint64_t revision = sulfur_scene_instance_structure_revision(runtime->instance);
    if (!audio->acoustics_prepared || revision != audio->acoustic_revision) {
        sulfur_scene_acoustic_geometry *geometry = NULL;
        status = bind_acoustic_appearance(runtime,&geometry);
        sulfur_audio_reverb_desc reverb;
        if (status == SULFUR_STATUS_SUCCESS) status = acoustic_room_reverb(runtime->instance,geometry,&reverb);
        for (size_t i = 0; i < audio->output_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            struct x3d_audio_output *output = &audio->outputs[i];
            if (reverb.wet > 0.f || output->reverb_owned) {
                status = sulfur_audio_renderer_set_reverb(output->renderer,reverb.wet > 0.f ? &reverb : NULL);
                if (status == SULFUR_STATUS_SUCCESS) output->reverb_owned = reverb.wet > 0.f;
            }
        }
        for (size_t i = 0; i < audio->output_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            status = sulfur_scene_audio_set_acoustics(audio->outputs[i].bridge,geometry,NULL);
            if (status == SULFUR_STATUS_SUCCESS)
                status = sulfur_scene_audio_set_reflections(audio->outputs[i].bridge,geometry != NULL);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_scene_acoustic_geometry_destroy(audio->acoustics);
            audio->acoustics = geometry;
            audio->acoustics_prepared = true;
            audio->acoustic_revision = revision;
        } else sulfur_scene_acoustic_geometry_destroy(geometry);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = evaluated_sensor_camera(runtime,runtime->time,runtime->aspect,&pose);
    sulfur_audio_listener listeners[X3D_AUDIO_LISTENER_LIMIT];
    for (size_t i = 0; i < audio->output_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        struct x3d_audio_output *output = &audio->outputs[i];
        const struct x3d_runtime_clip *authored = NULL;
        sulfur_scene_camera_pose listener_pose = pose;
        status = authored_audio_listener(runtime,i == 0 ? NULL : &output->node,&listener_pose,&authored);
        output->doppler = authored != NULL && authored->doppler;
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_audio_renderer_set_output_gain(output->renderer,authored != NULL ? authored->gain : i == 0 ? 1.f : 0.f);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_scene_audio_listener(output->bridge,&listener_pose,&listeners[i]);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = update_voices(runtime,runtime->time,&listeners[0]);
    for (size_t i = 0; i < audio->output_count && status == SULFUR_STATUS_SUCCESS; ++i)
        status = sulfur_scene_audio_update(audio->outputs[i].bridge,&listeners[i]);
    return status;
}

bool sulfur_x3d_runtime_take_anchor(sulfur_x3d_runtime *runtime,sulfur_x3d_anchor_activation *activation)
{
    if (runtime == NULL || activation == NULL || !runtime->root->pending_anchor.pending) return false;
    const struct x3d_pending_anchor pending = runtime->root->pending_anchor;
    runtime->root->pending_anchor.pending = false;
    const struct x3d_route_node *node = &pending.runtime->model->route_nodes[pending.node];
    const struct x3d_sensor_config *config = node->sensor;
    *activation = (sulfur_x3d_anchor_activation){.anchor = {node->scope+pending.runtime->scope_base,node->source},
        .description = config->description,.source = config->anchor_source,.urls = config->anchor_urls,
        .url_count = config->anchor_url_count,.parameters = config->anchor_parameters,
        .parameter_count = config->anchor_parameter_count,.timestamp = pending.timestamp};
    return true;
}

sulfur_status sulfur_x3d_runtime_enable_audio(sulfur_x3d_runtime *runtime,const sulfur_x3d_audio_config *config)
{
    if (runtime == NULL || runtime->root != runtime || runtime->audio != NULL || runtime->stepping || config == NULL ||
        config->renderer == NULL || config->sample_rate == 0 || !isfinite(config->time_origin))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    struct x3d_runtime_audio *audio = calloc(1,sizeof(*audio));
    if (audio == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    audio->config = *config;
    if (audio->config.max_sounds == 0) audio->config.max_sounds = X3D_AUDIO_SOUND_LIMIT;
    size_t capacity, occupied;
    sulfur_audio_renderer_element_capacity(config->renderer,&capacity);
    sulfur_audio_renderer_element_count(config->renderer,&occupied);
    audio->voice_capacity = capacity-occupied < audio->config.max_sounds ? capacity-occupied : audio->config.max_sounds;
    sulfur_status status = sulfur_scene_audio_create(runtime->instance,config->renderer,audio->config.max_sounds,
        &audio->bridge);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(audio);
        return status;
    }
    audio->outputs[0] = (struct x3d_audio_output){.bridge = audio->bridge,.renderer = config->renderer};
    audio->output_count = 1;
    runtime->audio = audio;
    return runtime->initialized ? update_audio(runtime) : SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_x3d_runtime_add_audio_listener(sulfur_x3d_runtime *runtime,sulfur_x3d_node_ref listener,
    sulfur_audio_renderer *renderer)
{
    if (runtime == NULL || runtime != runtime->root || runtime->audio == NULL || runtime->initialized ||
        runtime->stepping || renderer == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    struct x3d_runtime_audio *audio = runtime->audio;
    sulfur_x3d_runtime *scope = runtime_in_scope(runtime,listener.scope);
    bool found = false;
    for (uint32_t i = 0; scope != NULL && i < scope->model->node_count && !found; ++i) {
        const struct x3d_route_node *node = &scope->model->route_nodes[i];
        found = node->scope+scope->scope_base == listener.scope && node->source == listener.source_node &&
            node->node_type != NULL && strcmp(node->node_type,"ListenerPointSource") == 0;
    }
    if (!found) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (audio->output_count == X3D_AUDIO_LISTENER_LIMIT) return SULFUR_STATUS_RESOURCE_BUSY;
    for (size_t i = 1; i < audio->output_count; ++i) {
        const sulfur_x3d_node_ref other = audio->outputs[i].node;
        if (other.scope == listener.scope && other.source_node == listener.source_node)
            return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t capacity, occupied;
    sulfur_audio_renderer_element_capacity(renderer,&capacity);
    sulfur_audio_renderer_element_count(renderer,&occupied);
    if (occupied != 0) return SULFUR_STATUS_INVALID_ARGUMENT;
    struct x3d_audio_output output = {.node = listener,.renderer = renderer};
    sulfur_status status = sulfur_scene_audio_create(runtime->instance,renderer,audio->config.max_sounds,&output.bridge);
    sulfur_audio_renderer_group *group = audio->renderers;
    if (status == SULFUR_STATUS_SUCCESS && group == NULL) {
        size_t primary_elements;
        sulfur_audio_renderer_element_count(audio->config.renderer,&primary_elements);
        if (primary_elements != 0) status = SULFUR_STATUS_INVALID_ARGUMENT;
        else status = sulfur_audio_renderer_group_create(X3D_AUDIO_LISTENER_LIMIT,audio->config.max_sounds,&group);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_renderer_group_add(group,audio->config.renderer);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_renderer_group_add(group,renderer);
    if (status == SULFUR_STATUS_SUCCESS) {
        audio->renderers = group;
        audio->outputs[audio->output_count++] = output;
        if (audio->voice_capacity > capacity) audio->voice_capacity = capacity;
    } else {
        sulfur_scene_audio_destroy(output.bridge);
        if (audio->renderers == NULL) sulfur_audio_renderer_group_destroy(group);
    }
    return status;
}

sulfur_status sulfur_x3d_runtime_render_audio(sulfur_x3d_runtime *runtime,uint64_t frame,
    const sulfur_audio_buffer_view *destinations,size_t count)
{
    if (runtime == NULL || runtime != runtime->root || runtime->audio == NULL || runtime->stepping ||
        destinations == NULL || count != runtime->audio->output_count) return SULFUR_STATUS_INVALID_ARGUMENT;
    const struct x3d_runtime_audio *audio = runtime->audio;
    return audio->renderers == NULL ? sulfur_audio_renderer_render(audio->config.renderer,frame,destinations) :
        sulfur_audio_renderer_group_render(audio->renderers,frame,destinations);
}

sulfur_status sulfur_x3d_runtime_step(sulfur_x3d_runtime *runtime,double time,float aspect)
{
    if (runtime == NULL || runtime->stepping || !isfinite(time) || !(isfinite(aspect) && aspect > 0) ||
        (runtime->initialized && time < runtime->time) ||
        (runtime->script_preparing_step && time < runtime->script_step_time)) return SULFUR_STATUS_INVALID_ARGUMENT;
    runtime->stepping = true;
    runtime->aspect = aspect;
    if (runtime->script_config.worker_path != NULL) {
        if (!runtime->script_time_set) {
            runtime->script_start_time = time;
            runtime->script_time_set = true;
        }
        const double before_initialization = nextafter(runtime->script_start_time,-INFINITY);
        const double initialization_time = runtime->initialized ?
            (runtime->script_preparing_step ? runtime->script_step_time : time) :
            isfinite(before_initialization) ? before_initialization : runtime->script_start_time;
        const double cascade_time = script_cascade_time(runtime);
        const uint64_t order = script_callbacks_pending(runtime,0,true) ?
            UINT64_MAX : script_input_order(runtime,cascade_time);
        pump_scripts(runtime,initialization_time,cascade_time,order,false);
        if (runtime->shutting_down_scripts) {
            runtime->stepping = false;
            return SULFUR_STATUS_SUCCESS;
        }
        if (sulfur_x3d_runtime_scripts_initializing(runtime) || script_callbacks_pending(runtime,0,true)) {
            runtime->stepping = false;
            return SULFUR_STATUS_SUCCESS;
        }
        sulfur_status status = dispatch_routes(runtime);
        const double next_cascade = script_cascade_time(runtime);
        if (status == SULFUR_STATUS_SUCCESS && isfinite(next_cascade) &&
            !script_callbacks_pending(runtime,next_cascade,false))
            pump_scripts(runtime,initialization_time,next_cascade,UINT64_MAX,true);
        if (status != SULFUR_STATUS_SUCCESS || sulfur_x3d_runtime_scripts_pending(runtime)) {
            if (status == SULFUR_STATUS_SUCCESS && runtime->initialized)
                status = sulfur_scene_instance_update_at(runtime->instance,runtime->time);
            runtime->stepping = false;
            return status;
        }
    }
    initialize_inline_refresh(runtime,time);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (unsigned i = 0; i < 1024 && status == SULFUR_STATUS_SUCCESS; ++i) {
        const double boundary = runtime->initialized ? fmin(sulfur_time_sensors_deadline(runtime->instance,DBL_MAX/4),
            sulfur_x3d_runtime_motion_deadline(runtime)) : time;
        const double step = runtime->script_preparing_step ? runtime->script_step_time :
            boundary > runtime->time && boundary < time && runtime->initialized ? boundary : time;
        const double previous = runtime->initialized ? runtime->time : step;
        if (!runtime->script_preparing_step) status = settle_regions(runtime,previous,step,status);
        if (status == SULFUR_STATUS_SUCCESS && runtime->script_config.worker_path != NULL &&
            (sulfur_x3d_runtime_scripts_pending(runtime) || request_scripts_prepare(runtime,step))) {
            runtime->script_preparing_step = true;
            runtime->script_step_time = step;
            break;
        }
        runtime->script_preparing_step = false;
        if (status == SULFUR_STATUS_SUCCESS) status = advance_runtime_timers(runtime,step);
        runtime->initialized = true;
        runtime->time = step;
        if (status == SULFUR_STATUS_SUCCESS && (runtime->has_environment || runtime->inline_count != 0 ||
            runtime->structure_revision != sulfur_scene_instance_structure_revision(runtime->instance)))
            status = settle_regions(runtime,step,step,status);
        if (step == time || sulfur_x3d_runtime_scripts_pending(runtime)) break;
        if (i == 1023) status = SULFUR_STATUS_INVALID_RANGE;
    }
    if (status == SULFUR_STATUS_SUCCESS && runtime->initialized)
        status = sulfur_scene_instance_update_at(runtime->instance,runtime->time);
    if (status == SULFUR_STATUS_SUCCESS && runtime->initialized && runtime->audio != NULL) {
        status = update_audio(runtime);
        if (status == SULFUR_STATUS_SUCCESS) status = dispatch_routes(runtime);
    }
    runtime->stepping = false;
    return status;
}

static sulfur_status render_audio_streams(sulfur_x3d_runtime *runtime,size_t max_frames)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < runtime->voice_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        struct x3d_runtime_voice *voice = &runtime->voices[i];
        if (voice->stream_buffer == NULL) continue;
        size_t frames;
        status = sulfur_audio_stream_writable(voice->stream,&frames);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (frames > max_frames) frames = max_frames;
        sulfur_audio_buffer_view buffer;
        status = sulfur_audio_buffer_get_view(voice->stream_buffer,&buffer);
        while (status == SULFUR_STATUS_SUCCESS && frames != 0) {
            sulfur_audio_buffer_view block = buffer;
            if (block.frames > frames) block.frames = frames;
            status = sulfur_audio_graph_render(voice->graph,voice->stream_frame,&block);
            size_t written = 0;
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_stream_write(voice->stream,&block,&written);
            if (status == SULFUR_STATUS_SUCCESS && written != block.frames) status = SULFUR_STATUS_RESOURCE_BUSY;
            voice->stream_frame += written;
            frames -= written;
        }
    }
    for (uint32_t i = 0; i < runtime->inline_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) status = render_audio_streams(mounted,max_frames);
    }
    return status;
}

sulfur_status sulfur_x3d_runtime_render_streams(sulfur_x3d_runtime *runtime,size_t max_frames)
{
    if (runtime == NULL || runtime != runtime->root || runtime->audio == NULL || runtime->stepping)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    return render_audio_streams(runtime,max_frames);
}

sulfur_status sulfur_x3d_runtime_analyser_data(sulfur_x3d_runtime *runtime,sulfur_x3d_node_ref target,
    bool frequency,float *samples,size_t count)
{
    runtime = runtime_in_scope(runtime,target.scope);
    if (runtime == NULL || samples == NULL || count == 0 || runtime->root->stepping)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    const uint32_t scope = target.scope-runtime->scope_base;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        const struct x3d_route_node *node = &runtime->model->route_nodes[i];
        if (node->scope != scope || node->source != target.source_node || node->kind != ROUTE_AUDIO_PROCESSOR)
            continue;
        for (uint32_t j = 0; j < runtime->voice_count; ++j) {
            const struct x3d_runtime_graph *graph = runtime->voices[j].processing;
            if (graph == NULL) continue;
            for (uint32_t k = 0; k < graph->count; ++k) {
                const struct x3d_graph_node *entry = &graph->nodes[k];
                if (entry->definition != node->definition) continue;
                return frequency ? sulfur_audio_node_analyser_frequency_data(entry->node,samples,count) :
                    sulfur_audio_node_analyser_time_data(entry->node,samples,count);
            }
        }
    }
    return SULFUR_STATUS_UNSUPPORTED;
}

sulfur_status sulfur_x3d_runtime_set_convolver_impulse(sulfur_x3d_runtime *runtime,sulfur_x3d_node_ref target,
    const sulfur_audio_resource *impulse,bool normalize)
{
    runtime = runtime_in_scope(runtime,target.scope);
    if (runtime == NULL || runtime->root->stepping) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        const struct x3d_route_node *node = &runtime->model->route_nodes[i];
        if (node->scope != target.scope-runtime->scope_base || node->source != target.source_node ||
            strcmp(node->node_type,"Convolver") != 0) continue;
        uint32_t group = runtime_sound(runtime,node->definition);
        if (group == UINT32_MAX) return SULFUR_STATUS_UNSUPPORTED;
        sulfur_audio_resource *copy = NULL;
        if (impulse != NULL) {
            sulfur_audio_buffer_view view;
            sulfur_audio_resource_get_view(impulse,&view);
            if ((view.format.channel_count != 1 && view.format.channel_count != 2 && view.format.channel_count != 4) ||
                (runtime->root->audio != NULL && view.format.sample_rate != runtime->root->audio->config.sample_rate))
                return SULFUR_STATUS_UNSUPPORTED;
            sulfur_status status = sulfur_audio_resource_retain(impulse,&copy);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        for (uint32_t j = 0; j < runtime->voice_count; ++j) {
            struct x3d_runtime_voice *voice = &runtime->voices[j];
            if (voice->processing == NULL) continue;
            for (uint32_t k = 0; k < voice->processing->count; ++k) {
                struct x3d_graph_node *entry = &voice->processing->nodes[k];
                if (entry->group != group) continue;
                sulfur_audio_graph_collect(voice->graph,NULL);
                sulfur_status status = sulfur_audio_node_set_convolver(entry->node,copy,normalize);
                if (status != SULFUR_STATUS_SUCCESS) {
                    sulfur_audio_resource_destroy(copy);
                    return status;
                }
            }
        }
        struct x3d_audio_processor *processor = &runtime->sounds[group].processor;
        sulfur_audio_resource_destroy(processor->impulse);
        processor->impulse = copy;
        processor->normalize = normalize;
        processor->impulse_replaced = true;
        return SULFUR_STATUS_SUCCESS;
    }
    return SULFUR_STATUS_UNSUPPORTED;
}

static sulfur_status send_runtime_value(sulfur_x3d_runtime *runtime,sulfur_x3d_node_ref target,
    const char *name,sulfur_x3d_field_type type,const struct x3d_event_value *value)
{
    runtime = runtime_in_scope(runtime,target.scope);
    if (runtime == NULL || !runtime->root->initialized || runtime->root->stepping || name == NULL || target.source_node == UINT32_MAX)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_x3d_runtime *root = runtime->root;
    target.scope -= runtime->scope_base;
    if (!active_scope(runtime,target.scope)) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (uint32_t index = 0; index < runtime->model->node_count; ++index) {
        const struct x3d_route_node *node = &runtime->model->route_nodes[index];
        if (node->scope != target.scope || node->source != target.source_node) continue;
        const uint32_t i = runtime_route_field(runtime,node,name,false);
        if (i != UINT32_MAX && runtime->model->route_fields[i].definition->type == type) {
            sulfur_event_endpoint input;
            sulfur_status status = route_endpoint(runtime,i,false,&input);
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_send(runtime->events,input,root->time,value);
            return interactive_finish(root,root->time,status);
        }
        break;
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_x3d_runtime_send_nodes(sulfur_x3d_runtime *runtime,sulfur_x3d_node_ref target,
    const char *field,sulfur_x3d_field_type type,const sulfur_x3d_node_ref *nodes,size_t count)
{
    if (runtime == NULL || (count != 0 && nodes == NULL) || count > X3D_HIERARCHY_REFERENCES ||
        (type != SULFUR_X3D_MFNODE && (type != SULFUR_X3D_SFNODE || count > 1))) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_x3d_runtime *owner = runtime_in_scope(runtime,target.scope);
    if (owner == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    const uint32_t scope = target.scope-owner->scope_base;
    uint32_t definitions[X3D_HIERARCHY_REFERENCES];
    for (size_t i = 0; i < count; ++i) {
        if (nodes[i].scope != target.scope || nodes[i].source_node == UINT32_MAX) return SULFUR_STATUS_INVALID_ARGUMENT;
        uint32_t id = 0;
        for (; id < owner->model->definition_ref_count; ++id) {
            const sulfur_x3d_node_ref ref = owner->model->definition_refs[id].node;
            if (ref.scope == scope && ref.source_node == nodes[i].source_node) break;
        }
        const uint32_t definition = id+owner->mapping.definition;
        if (!definition_reference(owner,definition,scope)) return SULFUR_STATUS_INVALID_ARGUMENT;
        definitions[i] = definition;
    }
    return send_runtime_value(runtime,target,field,type,&(const struct x3d_event_value){.nodes = definitions,.count = count});
}

sulfur_status sulfur_x3d_runtime_send_strings(sulfur_x3d_runtime *runtime,sulfur_x3d_node_ref target,
    const char *field,sulfur_x3d_field_type type,const char *const *strings,size_t count)
{
    if ((count != 0 && strings == NULL) || count > X3D_URL_COUNT ||
        (type != SULFUR_X3D_MFSTRING && (type != SULFUR_X3D_SFSTRING || count != 1))) return SULFUR_STATUS_INVALID_ARGUMENT;
    char packed[X3D_URL_BYTES];
    size_t bytes = 0;
    for (size_t i = 0; i < count; ++i) {
        if (strings[i] == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
        const size_t length = strnlen(strings[i],sizeof(packed)-bytes);
        if (length == sizeof(packed)-bytes) return SULFUR_STATUS_INVALID_RANGE;
        memcpy(packed+bytes,strings[i],length+1);
        bytes += length+1;
    }
    const struct x3d_event_value value = type == SULFUR_X3D_SFSTRING ? (struct x3d_event_value){.text = packed} :
        (struct x3d_event_value){.strings = packed,.count = count,.bytes = bytes};
    return send_runtime_value(runtime,target,field,type,&value);
}

sulfur_status sulfur_x3d_runtime_send(sulfur_x3d_runtime *runtime,uint32_t scope,uint32_t source_node,
    const char *name,sulfur_x3d_field_type type,const double *components,size_t count)
{
    if (runtime == NULL || !runtime->initialized || runtime->stepping || name == NULL ||
        (count != 0 && components == NULL) || count > 1048576U*3U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    bool multiple, integer, color;
    unsigned tuple = x3d_numeric_field_shape(type,&multiple,&integer,&color);
    const bool boolean = type == SULFUR_X3D_SFBOOL || type == SULFUR_X3D_MFBOOL;
    if (boolean) {
        tuple = 1;
        multiple = type == SULFUR_X3D_MFBOOL;
    }
    if (tuple == 0 || (multiple ? count % tuple != 0 : count != tuple))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    struct x3d_event_value value = {.count = count};
    for (size_t i = 0; i < count; ++i) {
        const double component = components[i];
        if (!isfinite(component) || (boolean && component != 0 && component != 1) ||
            (integer && (component < INT32_MIN || component > INT32_MAX || trunc(component) != component)) ||
            (color && (component < 0 || component > 1))) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (i < 4) value.scalar[i] = component;
    }
    if (count > 4) value.values = components;
    return send_runtime_value(runtime,(sulfur_x3d_node_ref){scope,source_node},name,type,&value);
}

void sulfur_x3d_runtime_trace(sulfur_x3d_runtime *runtime,bool enabled)
{
    if (runtime != NULL) runtime->tracing = enabled;
}

const sulfur_x3d_route_trace *sulfur_x3d_runtime_get_trace(const sulfur_x3d_runtime *runtime,uint32_t index)
{
    return runtime != NULL && runtime->tracing && runtime->trace != NULL && index < runtime->model->route_count ?
        &runtime->trace[index] : NULL;
}

sulfur_status sulfur_x3d_get_document_binding(const sulfur_x3d *model, uint32_t document_index,
    uint32_t source_node, sulfur_x3d_binding *binding)
{
    const sulfur_x3d *source = document_model(model, document_index);
    if (source == NULL || binding == NULL || source_node >= source->binding_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t canonical = source->bindings[source_node].published.source_node;
    *binding = source->bindings[canonical].published;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_x3d_get_binding(const sulfur_x3d *model, uint32_t source_node, sulfur_x3d_binding *binding)
{
    return sulfur_x3d_get_document_binding(model, 0, source_node, binding);
}

const sulfur_mesh *sulfur_x3d_get_explicit_mesh(const sulfur_x3d *model, uint32_t source_node)
{
    if (model == NULL || source_node >= model->binding_count) {
        return NULL;
    }
    const uint32_t canonical = model->bindings[source_node].published.source_node;
    const struct x3d_mesh *mesh = model->bindings[canonical].geometry;
    return mesh == NULL ? NULL : mesh->explicit_mesh;
}

const sulfur_spatial_text *sulfur_x3d_get_text(const sulfur_x3d *model, uint32_t source_node)
{
    if (model == NULL || source_node >= model->binding_count) return NULL;
    const uint32_t canonical = model->bindings[source_node].published.source_node;
    const struct x3d_mesh *mesh = model->bindings[canonical].geometry;
    return mesh != NULL && mesh->is_text ? &mesh->text : NULL;
}

const char *sulfur_x3d_get_font_language(const sulfur_x3d *model, uint32_t source_node)
{
    if (model == NULL || source_node >= model->binding_count) return NULL;
    const uint32_t canonical = model->bindings[source_node].published.source_node;
    const struct x3d_binding *style = &model->bindings[canonical];
    return style->published.font_style == canonical ? (style->language != NULL ? style->language : "") : NULL;
}

const sulfur_x3d_material_texture *sulfur_x3d_get_material_texture(
    const sulfur_x3d *model, uint32_t material_node, const char *field)
{
    if (model == NULL || material_node >= model->binding_count || field == NULL) return NULL;
    const uint32_t canonical = model->bindings[material_node].published.source_node;
    const struct x3d_binding *binding = &model->bindings[canonical];
    for (uint32_t i = 0; i < binding->texture_count; ++i) {
        if (strcmp(binding->textures[i].field, field) == 0) return &binding->textures[i];
    }
    return NULL;
}

const sulfur_x3d_scene_info *sulfur_x3d_get_scene_info(const sulfur_x3d *model)
{
    return model == NULL ? NULL : &model->info;
}

const sulfur_x3d_document *sulfur_x3d_get_source_document(const sulfur_x3d *model)
{
    return model != NULL ? model->imported_document : NULL;
}

const char *sulfur_x3d_get_document_source(const sulfur_x3d *model, uint32_t document_index)
{
    const sulfur_x3d *source = document_model(model, document_index);
    return source != NULL ? source->source : NULL;
}

sulfur_status sulfur_x3d_get_viewpoint(const sulfur_x3d *model, uint32_t index, uint32_t *occurrence)
{
    if (model == NULL || index >= model->info.viewpoint_count || occurrence == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *occurrence = model->viewpoint_occurrences[index];
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_x3d_update_view(const sulfur_x3d *model, sulfur_scene_instance *instance, uint32_t index,
    float aspect)
{
    uint32_t occurrence;
    if (instance == NULL || model == NULL || sulfur_scene_instance_get_source_asset(instance) != model->asset ||
        sulfur_x3d_get_viewpoint(model,index,&occurrence) != SULFUR_STATUS_SUCCESS) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_status status = sulfur_scene_instance_update(instance);
    sulfur_scene_camera_pose pose;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_camera_pose(instance,occurrence,aspect,&pose);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_evaluate_camera(instance,&pose);
    if (status != SULFUR_STATUS_SUCCESS || model->headlight == UINT32_MAX) return status;
    const sulfur_scene_light *previous;
    status = sulfur_scene_instance_get_occurrence_light_description(instance,model->headlight,&previous);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (previous == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_scene_light light = *previous;
    light.enabled = sulfur_scene_instance_navigation(instance,occurrence).headlight;
    sulfur_mat4d world, inverse;
    sulfur_vec3d direction;
    status = sulfur_scene_instance_get_world_f64(instance,occurrence,&world,NULL);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_transform_inverse_f64(world,&inverse);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_quatd_rotate_vec3(pose.orientation,(sulfur_vec3d){0,0,-1},&direction);
    }
    if (status != SULFUR_STATUS_SUCCESS) return status;
    direction = sulfur_transform_direction_f64(inverse,direction);
    light.direction = (sulfur_vec3f){(float)direction.x,(float)direction.y,(float)direction.z};
    if (light.enabled != previous->enabled || light.direction.x != previous->direction.x ||
        light.direction.y != previous->direction.y || light.direction.z != previous->direction.z) {
        status = sulfur_scene_instance_set_occurrence_light(instance,model->headlight,&light);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_set_parent(instance,model->headlight,occurrence);
    return status == SULFUR_STATUS_SUCCESS ? sulfur_scene_instance_update(instance) : status;
}

static sulfur_status select_viewpoint(const sulfur_x3d *model, sulfur_scene_instance *instance, uint32_t index,
    float aspect, double time, bool animate)
{
    uint32_t occurrence;
    if (instance == NULL || model == NULL || sulfur_scene_instance_get_source_asset(instance) != model->asset ||
        sulfur_x3d_get_viewpoint(model,index,&occurrence) != SULFUR_STATUS_SUCCESS) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_scene_navigation navigation = sulfur_scene_instance_navigation(instance,occurrence);
    const sulfur_status status = sulfur_scene_instance_bind_viewpoint(instance,occurrence,aspect,
        animate ? navigation.transition : SULFUR_SCENE_CAMERA_TELEPORT,time,navigation.transition_time);
    return status == SULFUR_STATUS_SUCCESS ? sulfur_x3d_update_view(model,instance,index,aspect) : status;
}

sulfur_status sulfur_x3d_select_viewpoint(const sulfur_x3d *model, sulfur_scene_instance *instance, uint32_t index)
{
    return select_viewpoint(model,instance,index,1,0,false);
}

sulfur_status sulfur_x3d_select_viewpoint_at(const sulfur_x3d *model, sulfur_scene_instance *instance,
    uint32_t index, float aspect, double time)
{
    return select_viewpoint(model,instance,index,aspect,time,true);
}


const sulfur_x3d_scene_document_api *sulfur_x3d_scene_document_adapter(void)
{
    static const sulfur_x3d_scene_document_api adapter = {
        .config_default = sulfur_x3d_config_default,
        .destroy = sulfur_x3d_destroy,
        .document_convert = sulfur_x3d_document_convert,
        .document_destroy = sulfur_x3d_document_destroy,
        .document_load_file = sulfur_x3d_document_load_file,
        .document_load_memory = sulfur_x3d_document_load_memory,
        .get_config = sulfur_x3d_get_config,
        .get_scene = sulfur_x3d_get_scene,
        .get_scene_info = sulfur_x3d_get_scene_info,
        .inline_job_cancel = sulfur_x3d_inline_job_cancel,
        .inline_job_destroy = sulfur_x3d_inline_job_destroy,
        .inline_job_load = sulfur_x3d_inline_job_load,
        .route_count = sulfur_x3d_route_count,
        .runtime_cancel_input = sulfur_x3d_runtime_cancel_input,
        .runtime_complete_inline = sulfur_x3d_runtime_complete_inline,
        .runtime_create = sulfur_x3d_runtime_create,
        .runtime_destroy = sulfur_x3d_runtime_destroy,
        .runtime_diagnostics = sulfur_x3d_runtime_diagnostics,
        .runtime_enable_audio = sulfur_x3d_runtime_enable_audio,
        .runtime_enable_scripts_with_permission = sulfur_x3d_runtime_enable_scripts_with_permission,
        .runtime_inline_deadline = sulfur_x3d_runtime_inline_deadline,
        .runtime_key_input = sulfur_x3d_runtime_key_input,
        .runtime_pointer = sulfur_x3d_runtime_pointer,
        .runtime_shutdown_scripts = sulfur_x3d_runtime_shutdown_scripts,
        .runtime_step = sulfur_x3d_runtime_step,
        .runtime_take_inline = sulfur_x3d_runtime_take_inline,
        .select_viewpoint_at = sulfur_x3d_select_viewpoint_at,
    };
    return &adapter;
}
