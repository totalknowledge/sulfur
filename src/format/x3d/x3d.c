#define _GNU_SOURCE

#include <sulfur/format/mesh.h>
#include <sulfur/format/x3d_static_scene.h>
#include <sulfur/math/arithmetic.h>

#include "../asset_io_internal.h"

#include <ctype.h>
#include <expat.h>
#include <float.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <time.h>

enum element {
    X3D_ROOT, X3D_HEAD, X3D_META, X3D_SCENE, X3D_GROUP, X3D_TRANSFORM, X3D_SHAPE,
    X3D_APPEARANCE, X3D_MATERIAL, X3D_UNLIT, X3D_PHYSICAL,
    X3D_BOX, X3D_SPHERE, X3D_CYLINDER, X3D_CONE, X3D_DIRECTIONAL, X3D_VIEWPOINT, X3D_UNKNOWN, X3D_TWO_SIDED
};

struct x3d_mesh {
    struct x3d_mesh *next;
    sulfur_primitive_mesh *primitive;
    sulfur_mesh *explicit_mesh;
    sulfur_spatial_text text;
    sulfur_mesh_section sections[6];
    sulfur_mesh_material material;
    sulfur_mesh_asset asset;
    sulfur_mesh_material *local_materials;
    uint32_t *shared_materials;
    uint32_t first_shape, index;
    sulfur_vec3d origin;
    const char *geometry_type;
    bool solid, geometry_seen, appearance_seen, material_seen;
    bool rebased, is_text;
};

struct x3d_viewpoint {
    char *description;
};

struct x3d_binding {
    sulfur_x3d_binding published;
    struct x3d_mesh *geometry;
    sulfur_x3d_material_texture *textures;
    uint32_t texture_count;
    sulfur_mesh_map texture;
    sulfur_texture_transform uv_transform;
    sulfur_font *font;
    sulfur_spatial_text_options text_options;
    sulfur_font_style font_face;
    char *language;
    unsigned texture_components;
    uint32_t next_shape, root_definition, source_material;
    bool resource_ready, texture_resolved, font_resolved, inline_node;
};

struct sulfur_x3d {
    sulfur_scene *scene;
    const sulfur_scene_asset *asset;
    struct sulfur_x3d *next_document;
    char *source;
    sulfur_x3d_document *imported_document;
    uint32_t document_index, mesh_offset, material_offset, camera_offset, light_offset;
    uint32_t default_view, inline_count;
    bool default_headlight, canonical_source, bindings_published;
    struct x3d_mesh *meshes;
    sulfur_x3d_scene_info info;
    struct x3d_viewpoint *viewpoints;
    uint32_t description_count, viewpoint_capacity, headlight;
    uint32_t *viewpoint_occurrences;
    uint64_t geometry_bytes;
    struct x3d_binding *bindings;
    uint32_t binding_count;
    sulfur_mesh_image *images;
    uint32_t image_count;
    sulfur_font_cache *font_cache;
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

void sulfur_x3d_destroy(sulfur_x3d *document)
{
    if (document == NULL) return;
    sulfur_scene_destroy(document->scene);
    while (document->next_document != NULL) {
        sulfur_x3d *imported = document->next_document;
        document->next_document = imported->next_document;
        imported->next_document = NULL;
        sulfur_x3d_destroy(imported);
    }
    sulfur_x3d_document_destroy(document->imported_document);
    while (document->meshes != NULL) {
        struct x3d_mesh *mesh = document->meshes;
        document->meshes = mesh->next;
        sulfur_primitive_mesh_destroy(mesh->primitive);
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
        for (uint32_t t = 0; t < binding->texture_count; ++t) {
            free((void *)binding->textures[t].mapping);
        }
        free(binding->textures);
        free(binding->language);
    }
    free(document->bindings);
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
    void *bytes;
    size_t size;
    const sulfur_x3d_limits resolved = resolve_limits(limits);
    const asset_read_error error = asset_read_file(open(path,O_RDONLY|O_CLOEXEC|O_NONBLOCK),
        resolved.max_bytes,false,&bytes,&size);
    if (error != ASSET_READ_OK) {
        if (diagnostic != NULL) snprintf(diagnostic->reason,sizeof(diagnostic->reason),"cannot read X3D document");
        return error == ASSET_READ_LIMIT ? SULFUR_STATUS_INVALID_RANGE :
            error == ASSET_READ_ALLOCATE ? SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_status status = sulfur_x3d_load_memory(bytes,size,&resolved,diagnostic,out);
    free(bytes);
    return status;
}

enum { X3D_IMAGE_COUNT = 256 };

struct composition {
    const sulfur_x3d_config *config;
    sulfur_x3d *root, *last;
    sulfur_mesh_image *images;
    sulfur_font_cache *font_cache;
    uint32_t image_count, requests, documents, nodes, definitions;
    size_t transferred, parsed_bytes, image_bytes, geometry_bytes;
    struct timespec started;
    bool has_clock;
};

static sulfur_status composition_status(const struct composition *composition)
{
    if (composition->config->cancelled != NULL &&
        composition->config->cancelled(composition->config->cancel_user)) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    struct timespec now;
    if (composition->has_clock && clock_gettime(CLOCK_MONOTONIC, &now) == 0) {
        const int64_t elapsed = (int64_t)(now.tv_sec - composition->started.tv_sec) * 1000 +
            (now.tv_nsec - composition->started.tv_nsec) / 1000000;
        if (elapsed >= composition->config->composition.max_duration_ms) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

struct conversion {
    const sulfur_x3d_document *document;
    sulfur_x3d *model;
    sulfur_x3d_document_diagnostic *diagnostic;
    sulfur_mesh_material *materials;
    uint32_t material_count, material_capacity, default_material;
    struct composition *composition;
    double angle_unit, length_unit;
};

static void conversion_diagnostic(sulfur_x3d_document_diagnostic *diagnostic, sulfur_x3d_diagnostic_kind kind,
    const sulfur_x3d_node *node, const char *field, const char *reason)
{
    if (diagnostic == NULL) {
        return;
    }
    *diagnostic = (sulfur_x3d_document_diagnostic){.kind = kind};
    if (node != NULL) {
        diagnostic->line = node->line;
        diagnostic->column = node->column;
        snprintf(diagnostic->node, sizeof(diagnostic->node), "%s", node->type);
    }
    if (field != NULL) {
        snprintf(diagnostic->field, sizeof(diagnostic->field), "%s", field);
    }
    snprintf(diagnostic->reason, sizeof(diagnostic->reason), "%s", reason);
}

static void diagnostic_source(sulfur_x3d_document_diagnostic *diagnostic, const sulfur_x3d_document *document)
{
    const char *source = sulfur_x3d_get_info(document)->source;
    if (diagnostic != NULL && source != NULL) {
        snprintf(diagnostic->source, sizeof(diagnostic->source), "%s", source);
    }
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
    const sulfur_x3d_composition_limits *limits = &composition->config->composition;
    const size_t remaining = limits->max_transfer_bytes - composition->transferred;
    if (composition->requests == limits->max_requests || remaining == 0) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    ++composition->requests;
    status = sulfur_x3d_resolve_resource_at(conversion->document, node->id, index,
        limit < remaining ? limit : remaining, resource, location);
    if (status == SULFUR_STATUS_SUCCESS) {
        composition->transferred += resource->size;
        status = composition_status(composition);
    }
    return status;
}

static void unsupported(struct conversion *conversion, const sulfur_x3d_node *node,
    const char *field, const char *reason)
{
    sulfur_x3d_scene_info *info = &conversion->model->info;
    if (info->unsupported_count++ == 0) {
        conversion_diagnostic(&info->first_unsupported, SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED, node, field, reason);
        diagnostic_source(&info->first_unsupported, conversion->document);
    }
}

static sulfur_status invalid_field(struct conversion *conversion, const sulfur_x3d_node *node,
    const char *field, const char *reason)
{
    conversion_diagnostic(conversion->diagnostic, SULFUR_X3D_DIAGNOSTIC_FIELD, node, field, reason);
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
        unsupported(conversion, child, NULL, "Unsupported child in static scene conversion");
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

static sulfur_status pixel_image(const sulfur_x3d_image_field *image, const sulfur_image_limits *limits,
    sulfur_image **out)
{
    if (image->width > limits->max_dimension || image->height > limits->max_dimension ||
        (uint64_t)image->width * image->height > limits->max_decoded_bytes / 4U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t row = (size_t)image->width * 4U, size = row * image->height;
    uint8_t *pixels = malloc(size);
    if (pixels == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    const unsigned components = image->components;
    for (uint32_t y = 0; y < image->height; ++y) {
        const uint32_t *source = image->pixels + (size_t)(image->height - 1U - y) * image->width;
        uint8_t *destination = pixels + y * row;
        for (uint32_t x = 0; x < image->width; ++x, destination += 4) {
            const uint32_t packed = source[x];
            if (components <= 2U) {
                const uint8_t intensity = (uint8_t)(packed >> (8U * (components - 1U)));
                destination[0] = destination[1] = destination[2] = intensity;
            } else {
                const unsigned alpha_shift = (components == 4U) ? 8U : 0U;
                destination[0] = (uint8_t)(packed >> (16U + alpha_shift));
                destination[1] = (uint8_t)(packed >> (8U + alpha_shift));
                destination[2] = (uint8_t)(packed >> alpha_shift);
            }
            destination[3] = components == 2U || components == 4U ? (uint8_t)packed : 255U;
        }
    }
    const sulfur_image_info info = {.width = image->width, .height = image->height, .stride = row, .byte_count = size,
        .pixel_format = SULFUR_IMAGE_RGBA8, .color_encoding = SULFUR_IMAGE_COLOR_SRGB};
    const sulfur_status status = sulfur_image_create(&info, pixels, limits, out);
    free(pixels);
    return status;
}

static unsigned encoded_components(const sulfur_image *image)
{
    sulfur_image_png_info png;
    sulfur_image_jpeg_info jpeg;
    if (sulfur_image_get_png_info(image, &png) == SULFUR_STATUS_SUCCESS) {
        const bool gray = png.color_type == 0 || png.color_type == 4;
        const bool alpha = png.alpha_channel || png.transparency_chunk;
        return (gray ? 1U : 3U) + alpha;
    }
    if (sulfur_image_get_jpeg_info(image, &jpeg) == SULFUR_STATUS_SUCCESS) {
        return jpeg.color == SULFUR_IMAGE_JPEG_GRAYSCALE ? 1U : 3U;
    }
    return 0;
}

static sulfur_status resolve_texture(struct conversion *conversion, const sulfur_x3d_node *node)
{
    sulfur_x3d *model = conversion->model;
    struct x3d_binding *binding = &model->bindings[node->id];
    if (binding->texture_resolved) return SULFUR_STATUS_SUCCESS;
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
        inspect_fields(conversion, properties, "boundaryModeR boundaryModeS boundaryModeT");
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
            } else {
                unsupported(conversion, properties, names[i], "Unsupported texture boundary mode");
            }
        }
    }
    const sulfur_x3d_field *value = sulfur_x3d_find_field(document, node->id, field);
    if (value == NULL || value->count == 0 || (!packed && !document_boolean(conversion, node, "load"))) {
        return SULFUR_STATUS_SUCCESS;
    }
    struct composition *composition = conversion->composition;
    const size_t available = composition->config->composition.max_image_bytes - composition->image_bytes;
    sulfur_image_limits limits = {.max_dimension = X3D_IMAGE_DIMENSION, .max_source_bytes = X3D_IMAGE_SOURCE_BYTES,
        .max_decoded_bytes = available < (32U << 20) ? available : (32U << 20),
        .max_temporary_bytes = 64U << 20, .max_jpeg_coefficient_bytes = 32U << 20, .retain_png_samples = true};
    sulfur_image *image = NULL;
    char *path = NULL;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (packed) {
        if (limits.max_decoded_bytes < 4 || composition->image_count >= X3D_IMAGE_COUNT) {
            status = SULFUR_STATUS_INVALID_RANGE;
        } else {
            status = pixel_image(&value->value.image, &limits, &image);
        }
        binding->texture_components = value->value.image.components;
    } else {
        char failures[144] = {0};
        size_t written = 0;
        for (size_t i = 0; i < value->count; ++i) {
            const char *url = value->value.strings[i];
            const bool data = strncmp(url, "data:", 5) == 0;
            const bool legacy = composition->config->resolve_relative == NULL;
            for (uint32_t j = 0; legacy && !data && j < composition->image_count; ++j) {
                const sulfur_mesh_image *cached = &composition->images[j];
                if (cached->path != NULL && strcmp(cached->path, url) == 0) {
                    binding->texture_components = encoded_components(cached->image);
                    binding->texture.image = binding->published.image = j;
                    binding->texture.enabled = true;
                    return SULFUR_STATUS_SUCCESS;
                }
            }
            if (limits.max_decoded_bytes < 4 || composition->image_count >= X3D_IMAGE_COUNT) {
                snprintf(failures + written, sizeof(failures) - written, "%sURL %zu: image resource limit",
                    written != 0 ? "; " : "", i + 1);
                break;
            }
            const char *phase = "decode";
            if (data) {
                status = sulfur_image_decode_data_uri_with_limits(url, &limits, &image);
            } else {
                sulfur_asset_resource resource;
                sulfur_asset_location location;
                status = composition_resource(conversion, node, i, limits.max_source_bytes, &resource, &location);
                if (status == SULFUR_STATUS_SUCCESS && resource.size != 0) {
                    const char *identity = location.effective != NULL ? location.effective :
                        location.resolved != NULL ? location.resolved : legacy ? url : NULL;
                    for (uint32_t j = 0; identity != NULL && j < composition->image_count; ++j) {
                        const sulfur_mesh_image *cached = &composition->images[j];
                        if (cached->path != NULL && strcmp(cached->path, identity) == 0) {
                            binding->texture_components = encoded_components(cached->image);
                            binding->texture.image = binding->published.image = j;
                            binding->texture.enabled = true;
                            if (resource.release != NULL) {
                                resource.release(resource.data, resource.user);
                            }
                            return SULFUR_STATUS_SUCCESS;
                        }
                    }
                    status = sulfur_image_decode_memory_with_limits(resource.data, resource.size, &limits, &image);
                    if (status == SULFUR_STATUS_SUCCESS && identity != NULL && strlen(identity) < 4096) {
                        path = strdup(identity);
                        if (path == NULL) {
                            sulfur_image_destroy(image);
                            image = NULL;
                            status = SULFUR_STATUS_ALLOCATION_FAILED;
                        }
                    }
                } else {
                    phase = "retrieve";
                    if (status == SULFUR_STATUS_SUCCESS) status = SULFUR_STATUS_TRANSFER_FAILED;
                }
                if (resource.release != NULL) resource.release(resource.data, resource.user);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                binding->texture_components = encoded_components(image);
                if (binding->texture_components != 0) {
                    break;
                }
                status = SULFUR_STATUS_UNSUPPORTED;
                sulfur_image_destroy(image);
                image = NULL;
                free(path);
                path = NULL;
            }
            if (status == SULFUR_STATUS_ALLOCATION_FAILED || status == SULFUR_STATUS_RESOURCE_BUSY) return status;
            if (written < sizeof(failures) - 1) {
                const int chars = snprintf(failures + written, sizeof(failures) - written, "%s%zu %.32s %s: %s",
                    written != 0 ? "; " : "", i + 1, data ? "data URI" : url, phase,
                    status == SULFUR_STATUS_INVALID_RANGE ? "resource limit" : sulfur_status_string(status));
                if (chars > 0) {
                    written += (size_t)chars < sizeof(failures) - written ? (size_t)chars : sizeof(failures) - written - 1;
                }
            }
        }
        if (image == NULL) {
            unsupported(conversion, node, "url", failures);
            return SULFUR_STATUS_SUCCESS;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        if (status == SULFUR_STATUS_ALLOCATION_FAILED) return status;
        conversion_diagnostic(conversion->diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, node, "image",
            "PixelTexture exceeds configured dimension or decoded image limits");
        return status;
    }
    sulfur_image_info info;
    bool transparent;
    status = asset_image_info(image, &info, &transparent);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(path);
        sulfur_image_destroy(image);
        return status;
    }
    const size_t bytes = info.byte_count * (info.has_separate_data ? 2U : 1U);
    if (bytes > available) {
        free(path);
        sulfur_image_destroy(image);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    binding->texture.enabled = true;
    binding->texture.image = binding->published.image = composition->image_count++;
    composition->images[binding->texture.image] =
        (sulfur_mesh_image){.path = path, .image = image, .has_transparency = transparent};
    composition->image_bytes += bytes;
    return SULFUR_STATUS_SUCCESS;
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
        const sulfur_status status = resolve_texture(conversion, texture);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        const sulfur_mesh_map loaded = model->bindings[texture->id].texture;
        if (!loaded.enabled) continue;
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
        const sulfur_x3d_node *front = NULL, *back = NULL, *texture = NULL, *transform = NULL;
        inspect_fields(conversion, appearance, "alphaMode alphaCutoff");
        sulfur_status status = appearance_coverage(conversion, appearance, &binding->coverage);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document, appearance->first_child);
             child != NULL; child = sulfur_x3d_get_node(document, child->next_sibling)) {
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
                status = resolve_texture(conversion, texture);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                const struct x3d_binding *source = &conversion->model->bindings[texture->id];
                sulfur_mesh_map map = source->texture;
                if (!x3d_version_four(conversion) && map.enabled) {
                    map.replaces_color = source->texture_components >= 3;
                    map.replaces_alpha = (source->texture_components % 2) == 0;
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
    const sulfur_x3d_node *node;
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
    struct x3d_property_input properties[static X3D_PROPERTY_COUNT])
{
    const sulfur_x3d_document *document = conversion->document;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document, node->first_child); child != NULL;
         child = sulfur_x3d_get_node(document, child->next_sibling)) {
        const char *type = child->type;
        unsigned kind;
        if (strcmp(type, "Coordinate") == 0 || strcmp(type, "CoordinateDouble") == 0) {
            kind = X3D_COORD;
        } else if (strcmp(type, "Color") == 0 || strcmp(type, "ColorRGBA") == 0) {
            kind = X3D_COLOR;
        } else if (surface && strcmp(type, "Normal") == 0) {
            kind = X3D_NORMAL;
        } else if (surface && strcmp(type, "TextureCoordinate") == 0) {
            kind = X3D_TEXCOORD;
        } else {
            unsupported(conversion, child, NULL, "Unsupported geometry property");
            continue;
        }
        const sulfur_x3d_node *resolved = resolved_node(conversion, child, property_names[kind], true);
        if (resolved == NULL) {
            continue;
        }
        struct x3d_property_input *property = &properties[kind];
        if (property->node != NULL) {
            return invalid_field(conversion, child, "containerField", "Geometry has more than one property in this field");
        }
        property->node = resolved;
        if (kind == X3D_TEXCOORD && !x3d_version_four(conversion) &&
            sulfur_x3d_find_field(document, resolved->id, "mapping") != NULL) {
            return invalid_field(conversion, resolved, "mapping", "TextureCoordinate.mapping requires X3D 4.0");
        }
        inspect_fields(conversion, resolved, kind == X3D_TEXCOORD ? "point mapping" : property_fields[kind]);
        inspect_children(conversion, resolved);
        property->values = sulfur_x3d_find_field(document, resolved->id, property_fields[kind]);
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
    const sulfur_x3d_field *index = type->index == NULL ? NULL : sulfur_x3d_find_field(document, node->id, type->index);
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
        if (closed_faces && out->count - first > 1 && out->vertices[first] == out->vertices[out->count - 1]) {
            for (unsigned kind = X3D_NORMAL; kind < X3D_PROPERTY_COUNT; ++kind) {
                const struct x3d_property_input *property = &properties[kind];
                if (property->per_vertex && property->index != NULL &&
                    property->packed_indices[first] != property->packed_indices[out->count - 1]) {
                    return invalid_field(conversion, node, property->index->name, "Closing corner has a different attribute index");
                }
            }
            --out->count;
        }
        const uint32_t size = out->count - first;
        if (size < minimum) {
            return invalid_field(conversion, node, field, "Empty or undersized polygon, strip, fan or polyline");
        }
        if (polygons && size > X3D_POLYGON_CORNERS) {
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

struct x3d_packed_position {
    sulfur_vec3f position;
    uint32_t source;
};

static int compare_packed_position(const void *left, const void *right)
{
    const sulfur_vec3f a = ((const struct x3d_packed_position *)left)->position;
    const sulfur_vec3f b = ((const struct x3d_packed_position *)right)->position;
    if (a.x != b.x) return a.x < b.x ? -1 : 1;
    if (a.y != b.y) return a.y < b.y ? -1 : 1;
    if (a.z != b.z) return a.z < b.z ? -1 : 1;
    return 0;
}

static sulfur_status rebased_positions(struct conversion *conversion, const struct x3d_topology_input *topology,
    const struct x3d_property_input *property, struct x3d_mesh *mesh)
{
    const double *values = property->values->value.numbers;
    const uint32_t count = attribute_count(property);
    bool *used = calloc(count, sizeof(*used));
    struct x3d_packed_position *packed = malloc(count * sizeof(*packed));
    if (used == NULL || packed == NULL) {
        free(packed);
        free(used);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    double low[3], high[3];
    const double *first = values + (size_t)topology->vertices[0] * 3;
    for (unsigned axis = 0; axis < 3; ++axis) {
        low[axis] = high[axis] = first[axis];
    }
    for (uint32_t i = 0; i < topology->count; ++i) {
        const uint32_t source = topology->vertices[i];
        used[source] = true;
        for (unsigned axis = 0; axis < 3; ++axis) {
            const double v = values[(size_t)source * 3 + axis];
            low[axis] = fmin(low[axis], v);
            high[axis] = fmax(high[axis], v);
        }
    }
    double center[3];
    for (unsigned axis = 0; axis < 3; ++axis) {
        center[axis] = low[axis] == high[axis] ? low[axis] : .5 * low[axis] + .5 * high[axis];
    }
    mesh->origin = coordinate_value(center);
    mesh->rebased = true;
    sulfur_vec3f *positions = property->data;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    uint32_t used_count = 0;
    bool rounded = false;
    for (uint32_t i = 0; i < count; ++i) {
        if (!used[i]) {
            continue;
        }
        const sulfur_vec3d value = coordinate_value(values + (size_t)i * 3);
        const sulfur_vec3d p = sulfur_vec3d_sub(value, mesh->origin);
        if (fabs(p.x) > FLT_MAX || fabs(p.y) > FLT_MAX || fabs(p.z) > FLT_MAX) {
            status = invalid_field(conversion, property->node, "point", "CoordinateDouble local range exceeds FP32 mesh positions");
            break;
        }
        positions[i] = (sulfur_vec3f){(float)p.x, (float)p.y, (float)p.z};
        const sulfur_vec3f f = positions[i];
        rounded |= mesh->origin.x + f.x != value.x || mesh->origin.y + f.y != value.y || mesh->origin.z + f.z != value.z;
        packed[used_count++] = (struct x3d_packed_position){f, i};
    }
    if (status == SULFUR_STATUS_SUCCESS && rounded) {
        qsort(packed, used_count, sizeof(*packed), compare_packed_position);
        for (uint32_t i = 1; i < used_count; ++i) {
            if (compare_packed_position(&packed[i - 1], &packed[i]) != 0) {
                continue;
            }
            const double *a = values + (size_t)packed[i - 1].source * 3;
            const double *b = values + (size_t)packed[i].source * 3;
            if (a[0] != b[0] || a[1] != b[1] || a[2] != b[2]) {
                status = invalid_field(conversion, property->node, "point", "Distinct CoordinateDouble points collapse in FP32");
                break;
            }
        }
    }
    free(packed);
    free(used);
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
        return rebased_positions(conversion, topology, property, mesh);
    }
    const unsigned tuple = property->values->tuple_size;
    for (uint32_t i = 0; i < count; ++i) {
        const double *value = property->values->value.numbers + (size_t)i * tuple;
        switch (kind) {
        case X3D_COORD:
            ((sulfur_vec3f *)property->data)[i] = (sulfur_vec3f){(float)value[0], (float)value[1], (float)value[2]};
            break;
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

static sulfur_status default_polygon_texcoords(const struct x3d_topology_input *topology,
    const struct x3d_property_input *positions, struct x3d_property_input *texcoords)
{
    const sulfur_vec3f *points = positions->data;
    const uint32_t count = attribute_count(positions);
    const sulfur_vec3f first = points[topology->vertices[0]];
    double low[3] = {first.x, first.y, first.z}, high[3] = {first.x, first.y, first.z};
    for (uint32_t i = 1; i < topology->count; ++i) {
        const sulfur_vec3f p = points[topology->vertices[i]];
        const double xyz[] = {p.x, p.y, p.z};
        for (unsigned j = 0; j < 3; ++j) {
            low[j] = fmin(low[j], xyz[j]);
            high[j] = fmax(high[j], xyz[j]);
        }
    }
    const double extent[] = {high[0] - low[0], high[1] - low[1], high[2] - low[2]};
    unsigned s = extent[1] > extent[0] ? 1 : 0;
    s = extent[2] > extent[s] ? 2 : s;
    unsigned t = s == 0 ? 1 : 0;
    for (unsigned j = t + 1; j < 3; ++j) {
        if (j != s && extent[j] > extent[t]) {
            t = j;
        }
    }
    sulfur_vec2f *uv = calloc(count, sizeof(*uv));
    if (uv == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0; i < topology->count && extent[s] > 0; ++i) {
        const uint32_t vertex = topology->vertices[i];
        const sulfur_vec3f p = points[vertex];
        const double xyz[] = {p.x, p.y, p.z};
        uv[vertex] = (sulfur_vec2f){(float)((xyz[s] - low[s]) / extent[s]), (float)((xyz[t] - low[t]) / extent[s])};
    }
    texcoords->data = uv;
    texcoords->attribute = (sulfur_mesh_attribute){.data = uv, .count = count, .byte_count = count * sizeof(*uv)};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status build_explicit_mesh(const struct x3d_geometry_type *type,
    const struct x3d_topology_input *topology, const sulfur_mesh_batch *input, const sulfur_mesh_build_options *options,
    sulfur_mesh **mesh)
{
    if (type->topology == SULFUR_MESH_INPUT_POLYGONS || type->face_size != 0) {
        return sulfur_mesh_build(input, options, NULL, 0, NULL, 0, mesh);
    }
    const bool lines = type->topology == SULFUR_MESH_INPUT_LINE_STRIP;
    sulfur_mesh_builder *builder = NULL;
    sulfur_status status = sulfur_mesh_builder_create(options, NULL, 0, NULL, 0, &builder);
    const uint32_t count = input->positions.count;
    sulfur_mesh_vertex_source *sources = malloc(count * sizeof(*sources));
    uint32_t *face_ids = malloc(topology->largest_run * sizeof(*face_ids));
    if (status == SULFUR_STATUS_SUCCESS && (sources == NULL || face_ids == NULL)) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sources[i] = (sulfur_mesh_vertex_source){.position = i, .control_point = UINT32_MAX,
            .skin = UINT32_MAX, .morph = UINT32_MAX};
    }
    uint32_t corner = 0, face = 0;
    for (uint32_t run = 0; run < topology->runs && status == SULFUR_STATUS_SUCCESS; ++run) {
        const uint32_t length = topology->sizes[run];
        sulfur_mesh_batch batch = *input;
        batch.corner_count = length;
        batch.vertices += corner;
        batch.position_sources = sources;
        batch.position_source_count = count;
        batch.face_ids = face_ids;
        batch.face_count = length - (lines ? 1 : 2);
        for (uint32_t j = 0; j < batch.face_count; ++j) {
            face_ids[j] = lines ? run : face + j;
        }
        uint32_t color_id;
        if (batch.colors.data != NULL && batch.colors.rate == SULFUR_MESH_ATTRIBUTE_FACE) {
            color_id = batch.colors.indices == NULL ? run : batch.colors.indices[run];
            batch.colors.rate = SULFUR_MESH_ATTRIBUTE_CONSTANT;
            batch.colors.indices = &color_id;
            batch.colors.index_count = 1;
        } else if (batch.colors.rate == SULFUR_MESH_ATTRIBUTE_CORNER) {
            batch.colors.indices += corner;
            batch.colors.index_count = length;
        }
        status = sulfur_mesh_builder_append(builder, &batch);
        corner += length;
        face += batch.face_count;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_mesh_builder_finish(builder, mesh);
    }
    free(face_ids);
    free(sources);
    sulfur_mesh_builder_destroy(builder);
    return status;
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
    sulfur_status status = geometry_properties(conversion, node, surface, properties);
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
    if (status == SULFUR_STATUS_SUCCESS) {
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
    if (status == SULFUR_STATUS_SUCCESS && topology.count != 0) {
        for (unsigned kind = 0; kind < X3D_PROPERTY_COUNT && status == SULFUR_STATUS_SUCCESS; ++kind) {
            status = pack_geometry_property(conversion, node, kind, &topology, face_count, &properties[kind], mesh);
        }
        if (status == SULFUR_STATUS_SUCCESS && surface && properties[X3D_TEXCOORD].node == NULL) {
            status = default_polygon_texcoords(&topology, &properties[X3D_COORD], &properties[X3D_TEXCOORD]);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            const sulfur_mesh_batch batch = {.positions = properties[X3D_COORD].attribute,
                .normals = properties[X3D_NORMAL].attribute, .colors = properties[X3D_COLOR].attribute,
                .texcoords = properties[X3D_TEXCOORD].attribute, .vertices = topology.vertices,
                .corner_count = topology.count, .polygon_sizes = polygons ? topology.sizes : NULL,
                .polygon_count = polygons ? topology.runs : 0, .topology = type->topology, .material = UINT32_MAX,
                .reverse_winding = surface && !document_boolean(conversion, node, "ccw")};
            const sulfur_mesh_build_options options = {.limits = {.max_polygon_size = X3D_POLYGON_CORNERS,
                    .max_retained_bytes = (size_t)(available_bytes - sizeof(*mesh)), .max_temporary_bytes = 256U << 20},
                .normals = !surface || properties[X3D_NORMAL].node != NULL ? SULFUR_MESH_NORMAL_KEEP :
                    crease > 0 ? SULFUR_MESH_NORMAL_MISSING_SMOOTH : SULFUR_MESH_NORMAL_MISSING_FLAT,
                .crease_radians = fmin(crease, pi),
                .deduplication = SULFUR_MESH_DEDUP_SOURCE, .combine_sections = true,
                .preserve_position_ids = true, .retain_attribute_origins = true};
            status = build_explicit_mesh(type, &topology, &batch, &options, &mesh->explicit_mesh);
            if (status == SULFUR_STATUS_INVALID_ARGUMENT || status == SULFUR_STATUS_INVALID_RANGE) {
                conversion_diagnostic(conversion->diagnostic, SULFUR_X3D_DIAGNOSTIC_FIELD, node,
                    type->index != NULL ? type->index : type->counts,
                    polygons ? "Cannot triangulate polygon: check planarity, intersections, duplicate or collinear corners, and mesh limits" :
                    "Cannot build geometry: check degenerate elements, coordinate precision, and mesh limits");
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_mesh_edit edit;
            status = sulfur_mesh_get_edit(mesh->explicit_mesh, &edit);
            mesh->asset = *sulfur_mesh_view(mesh->explicit_mesh);
            if (status == SULFUR_STATUS_SUCCESS) {
                edit.sections[0].double_sided = surface && !document_boolean(conversion, node, "solid");
                edit.sections[0].single_sided = surface && !edit.sections[0].double_sided;
                edit.sections[0].vertex_color_replaces_diffuse = mesh->asset.colors != NULL;
                edit.sections[0].vertex_alpha_replaces_opacity =
                    properties[X3D_COLOR].values != NULL && properties[X3D_COLOR].values->tuple_size == 4;
                edit.sections[0].unlit_uses_emissive = !surface;
            }
        }
    }
    const sulfur_x3d_node *coord = properties[X3D_COORD].node, *normal = properties[X3D_NORMAL].node,
        *color = properties[X3D_COLOR].node, *texcoord = properties[X3D_TEXCOORD].node;
    sulfur_x3d_binding *binding = &conversion->model->bindings[node->id].published;
    binding->coord = coord != NULL ? coord->id : UINT32_MAX;
    binding->normal = normal != NULL ? normal->id : UINT32_MAX;
    binding->color = color != NULL ? color->id : UINT32_MAX;
    binding->texcoord = texcoord != NULL ? texcoord->id : UINT32_MAX;
    mesh->geometry_type = type->name;
    for (unsigned kind = 0; kind < X3D_PROPERTY_COUNT; ++kind) {
        free(properties[kind].data);
        free(properties[kind].packed_indices);
    }
    free(topology.vertices);
    free(topology.sizes);
    return status;
}

static sulfur_status text_from_document(struct conversion *conversion, const sulfur_x3d_node *node, struct x3d_mesh *mesh)
{
    mesh->is_text = true;
    mesh->geometry_type = "Text";
    sulfur_x3d *model = conversion->model;
    const sulfur_x3d_document *document = conversion->document;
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
    if (strings == NULL || strings->count == 0) return SULFUR_STATUS_SUCCESS;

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
            unsupported(conversion, style != NULL ? style : node, style != NULL ? "family" : NULL, "No compatible TrueType font");
            return SULFUR_STATUS_SUCCESS;
        }
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (style_binding != NULL) {
            style_binding->font = font;
            style_binding->font_resolved = true;
        }
    }

    const sulfur_mesh_limits limits = {.max_indices = 262144, .max_retained_bytes = 16U << 20, .max_temporary_bytes = 32U << 20};
    status = sulfur_spatial_text_build(font, strings->value.strings, strings->count,
        lengths != NULL ? lengths->value.numbers : NULL, lengths != NULL ? lengths->count : 0, &options, &limits, &mesh->text);
    if (status == SULFUR_STATUS_INVALID_RANGE) return geometry_limit(conversion, node, "string", "Text exceeds its layout or geometry limits");
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (mesh->text.missing_glyphs != 0) unsupported(conversion, node, "string", "Missing glyphs use the font's fallback character");
    if (mesh->text.mesh != NULL) {
        mesh->explicit_mesh = mesh->text.mesh;
        mesh->asset = *sulfur_mesh_view(mesh->text.mesh);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status resolve_geometry(struct conversion *conversion, const sulfur_x3d_node *node)
{
    struct x3d_binding *binding = &conversion->model->bindings[node->id];
    if (binding->resource_ready) {
        return SULFUR_STATUS_SUCCESS;
    }
    binding->resource_ready = true;

    struct x3d_mesh *mesh = calloc(1, sizeof(*mesh));
    if (mesh == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const struct x3d_geometry_type *type = explicit_geometry(node->type);
    sulfur_status status = strcmp(node->type, "Text") == 0 ? text_from_document(conversion, node, mesh) :
        type == NULL ? geometry_from_document(conversion, node, mesh) :
            explicit_mesh_from_document(conversion, node, type, mesh);
    uint64_t bytes = sizeof(*mesh);
    if (status == SULFUR_STATUS_SUCCESS && mesh->primitive != NULL) {
        status = sulfur_mesh_asset_from_primitive(mesh->primitive, mesh->sections,
            sizeof(mesh->sections) / sizeof(*mesh->sections), &mesh->asset);
        const sulfur_mesh_asset *asset = &mesh->asset;
        bytes += (uint64_t)asset->vertex_count * (2 * sizeof(sulfur_vec3f) + sizeof(sulfur_vec2f) +
            (asset->colors != NULL ? sizeof(sulfur_vec4f) : 0) + (asset->tangents != NULL ? sizeof(sulfur_vec4f) : 0)) +
            (uint64_t)asset->index_count * sizeof(uint32_t);
    } else if (status == SULFUR_STATUS_SUCCESS && mesh->explicit_mesh != NULL) {
        sulfur_mesh_memory memory;
        status = sulfur_mesh_get_memory(mesh->explicit_mesh, &memory);
        if (status == SULFUR_STATUS_SUCCESS) {
            bytes += memory.retained_bytes;
        }
    }
    bytes += mesh->text.line_count * sizeof(*mesh->text.lines);
    if (status == SULFUR_STATUS_SUCCESS && (mesh->asset.section_count != 0 || mesh->is_text)) {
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
    if (mesh->is_text) sulfur_spatial_text_destroy(&mesh->text);
    else sulfur_mesh_destroy(mesh->explicit_mesh);
    free(mesh);
    return status;
}

static sulfur_status shape_resources(struct conversion *conversion, const sulfur_x3d_node *shape)
{
    const sulfur_x3d_document *document = conversion->document;
    const sulfur_x3d_node *geometry = NULL, *appearance = NULL;
    inspect_fields(conversion, shape, "bboxCenter bboxSize visible castShadow");
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document, shape->first_child); child != NULL;
         child = sulfur_x3d_get_node(document, child->next_sibling)) {
        if (primitive_type(child->type) != X3D_UNKNOWN || explicit_geometry(child->type) != NULL ||
            strcmp(child->type, "Text") == 0) {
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
        if (mesh != NULL && mesh->asset.section_count != 0) {
            binding->next_shape = mesh->first_shape;
            mesh->first_shape = shape->id;
        }
    }
    return status;
}

static void inspect_texture_mappings(struct conversion *conversion, const sulfur_x3d_binding *shape,
    uint32_t texcoord)
{
    const sulfur_x3d *model = conversion->model;
    const uint32_t material_id = model->bindings[shape->appearance].source_material;
    if (material_id == UINT32_MAX) return;
    const struct x3d_binding *material = &model->bindings[material_id];
    if (material->texture_count == 0) return;
    const sulfur_x3d_document *document = conversion->document;
    const sulfur_x3d_field *coordinate_mapping = sulfur_x3d_find_field(document, texcoord, "mapping");
    const sulfur_x3d_field *transform_mapping = sulfur_x3d_find_field(document, shape->texture_transform, "mapping");
    for (uint32_t i = 0; i < material->texture_count; ++i) {
        const sulfur_x3d_material_texture *association = &material->textures[i];
        if (*association->mapping == '\0' || association->texture_node == UINT32_MAX) continue;
        const bool coord_match = coordinate_mapping != NULL &&
            strcmp(association->mapping, coordinate_mapping->value.strings[0]) == 0;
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
            mesh->sections[i].double_sided = !mesh->solid;
            mesh->sections[i].single_sided = mesh->solid;
        }
    }
    mesh->asset.materials = mesh->local_materials;
    mesh->asset.material_count = count;
    mesh->asset.images = conversion->composition->images;
    mesh->asset.image_count = conversion->composition->image_count;
    static const uint32_t front_slots[6] = {0};
    static const uint32_t back_slots[6] = {1, 1, 1, 1, 1, 1};
    const sulfur_scene_mesh descriptor = {.name = mesh->geometry_type != NULL ? mesh->geometry_type : "X3D primitive",
        .geometry = mesh->asset,
        .material_slots = front_slots, .shared_materials = mesh->shared_materials, .back_material_slots = back_slots};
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
            inspect_texture_mappings(conversion, binding, resource->published.texcoord);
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
        if (binding->geometry != NULL && binding->geometry->asset.section_count != 0) {
            status = publish_mesh(conversion, binding, scratch, scratch + count);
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

static sulfur_status spatial_definition(struct conversion *conversion, const sulfur_x3d_node *source,
    uint32_t depth, uint32_t *out)
{
    *out = UINT32_MAX;
    const bool shape = strcmp(source->type, "Shape") == 0;
    const bool transform = strcmp(source->type, "Transform") == 0;
    const bool collision = strcmp(source->type, "Collision") == 0;
    const bool lod = strcmp(source->type, "LOD") == 0;
    const bool group = strcmp(source->type, "Group") == 0 || collision || lod;
    const bool viewpoint = strcmp(source->type, "Viewpoint") == 0;
    const bool inline_node = strcmp(source->type, "Inline") == 0;
    const sulfur_light_type light_type = authored_light_type(source);
    const bool authored_light = light_type != SULFUR_LIGHT_UNSUPPORTED;
    if (!shape && !transform && !group && !viewpoint && !authored_light && !inline_node) {
        unsupported(conversion, source, NULL, "Unsupported grouping child");
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_x3d_node *node = resolved_node(conversion, source, "children", !viewpoint);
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
    definition.id = node->id;
    definition.name = node->def != NULL ? node->def : node->type;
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
                return invalid_field(conversion, node, "direction", "Light direction must be nonzero");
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
    definition.visible = document_boolean(conversion, node, "visible");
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
            if (refresh != NULL && refresh->value.numbers[0] > 0) {
                unsupported(conversion, node, "autoRefresh", "Automatic refresh requires runtime scene events");
            }
        }
        conversion->model->bindings[node->id].inline_node = true;
        ++conversion->model->inline_count;
        status = sulfur_scene_set_definition(scene, binding->definition, &definition);
    } else if (status == SULFUR_STATUS_SUCCESS && shape) {
        status = shape_resources(conversion, node);
    } else if (status == SULFUR_STATUS_SUCCESS) {
        inspect_fields(conversion, node, transform ? "bboxCenter bboxSize visible center rotation scale scaleOrientation translation" :
            collision ? "bboxCenter bboxSize visible enabled" :
            lod ? "bboxCenter bboxSize visible center range forceTransitions" : "bboxCenter bboxSize visible");
        if (lod) {
            unsupported(conversion, node, NULL, "Static rendering uses the first LOD child");
        }
        if (collision && document_boolean(conversion, node, "enabled")) {
            unsupported(conversion, node, "enabled", "Collision detection is unavailable in static scenes");
        }
        const sulfur_x3d_document *document = conversion->document;
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document, node->first_child);
             child != NULL && status == SULFUR_STATUS_SUCCESS; child = sulfur_x3d_get_node(document, child->next_sibling)) {
            if (lod && strncmp(child->type, "Metadata", 8) == 0) {
                continue;
            }
            if (collision && child->container_field != NULL && strcmp(child->container_field, "proxy") == 0) {
                unsupported(conversion, child, "proxy", "Collision proxy is outside static rendering");
                continue;
            }
            uint32_t child_definition, edge;
            status = spatial_definition(conversion, child, depth + 1, &child_definition);
            if (status == SULFUR_STATUS_SUCCESS && child_definition != UINT32_MAX) {
                status = sulfur_scene_add_definition_child(scene, binding->definition, child_definition, &edge);
                if (status == SULFUR_STATUS_INVALID_RANGE) {
                    conversion_diagnostic(conversion->diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, child, NULL,
                        "Shared hierarchy exceeds Scene depth or occurrence limits");
                }
            }
            if (lod) {
                break;
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *out = binding->definition;
    }
    return status;
}

static sulfur_status viewpoint_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    uint32_t *definition)
{
    sulfur_x3d *model = conversion->model;
    sulfur_scene_node occurrence = sulfur_scene_node_default();
    sulfur_scene_camera camera = {.forward = {0, 0, -1}, .up = {0, 1, 0}, .minimum_fov = true,
        .vertical_fov = SULFUR_MATH_PI_F32 / 4, .near_plane = .1f, .far_plane = 1000};
    const char *description = node == NULL ? "Default Viewpoint" : "Viewpoint";
    occurrence.rest.translation = (sulfur_vec3f){0, 0, 10};
    occurrence.id = node == NULL ? UINT64_MAX : node->id;
    if (node != NULL) {
        inspect_fields(conversion, node, "position orientation fieldOfView description");
        inspect_children(conversion, node);
        const sulfur_x3d_field *fov = sulfur_x3d_find_field(conversion->document, node->id, "fieldOfView");
        if (fov != NULL) camera.vertical_fov = (float)(fov->value.numbers[0] * conversion->angle_unit);
        if (!(camera.vertical_fov > 0 && camera.vertical_fov < SULFUR_MATH_PI_F32)) {
            return invalid_field(conversion, node, "fieldOfView", "Field of view must be between zero and pi");
        }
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
    return status;
}

static sulfur_status prepare_document(const sulfur_x3d_document *document, struct composition *composition,
    bool root_document, sulfur_x3d_document_diagnostic *diagnostic, sulfur_x3d **out)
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
            model->bindings[i].root_definition = UINT32_MAX;
            model->bindings[i].published = (sulfur_x3d_binding){
                .source_node = node->use == NULL ? i : node->use_target, .definition = UINT32_MAX,
                .mesh = UINT32_MAX, .appearance = UINT32_MAX, .material = UINT32_MAX, .back_material = UINT32_MAX,
                .coord = UINT32_MAX, .normal = UINT32_MAX, .color = UINT32_MAX, .texcoord = UINT32_MAX,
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
    model->default_view = UINT32_MAX;
    sulfur_status status = sulfur_scene_create(NULL, &model->scene);
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_scene_limits limits = {.max_depth = X3D_SCENE_DEPTH, .max_occurrences = X3D_SCENE_OCCURRENCES};
        status = sulfur_scene_set_limits(model->scene, &limits);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_set_unit_meters(model->scene, conversion.length_unit);
    }
    bool background_set = false, navigation_set = false, headlight = true;
    const sulfur_x3d_node *failed_node = NULL;
    for (const sulfur_x3d_node *node = sulfur_x3d_get_node(document, info->first_node);
         node != NULL && status == SULFUR_STATUS_SUCCESS; node = sulfur_x3d_get_node(document, node->next_sibling)) {
        status = composition_status(composition);
        if (status != SULFUR_STATUS_SUCCESS) {
            failed_node = node;
            break;
        }
        if (strcmp(node->type, "Shape") == 0 || strcmp(node->type, "Group") == 0 ||
            strcmp(node->type, "Transform") == 0 || strcmp(node->type, "Viewpoint") == 0 ||
            strcmp(node->type, "Inline") == 0 || strcmp(node->type, "LOD") == 0 || strcmp(node->type, "Collision") == 0 || authored_light_type(node) != SULFUR_LIGHT_UNSUPPORTED) {
            status = spatial_definition(&conversion, node, 1, &model->bindings[node->id].root_definition);
        } else if (resolved_node(&conversion, node, "children", false) == NULL) {
            continue;
        } else if (strcmp(node->type, "WorldInfo") == 0) {
            inspect_fields(&conversion, node, "title info");
            inspect_children(&conversion, node);
        } else if (strcmp(node->type, "Background") == 0 && !background_set) {
            background_set = true;
            inspect_fields(&conversion, node, "skyColor");
            inspect_children(&conversion, node);
            const sulfur_x3d_field *sky = sulfur_x3d_find_field(document, node->id, "skyColor");
            if (root_document && sky != NULL && sky->count == 1) {
                model->info.background = document_vector(&conversion, node, "skyColor", (sulfur_vec3f){0});
            } else if (root_document && sky != NULL) {
                unsupported(&conversion, node, "skyColor", "Only a single sky color is supported");
            }
        } else if (strcmp(node->type, "NavigationInfo") == 0 && !navigation_set) {
            navigation_set = true;
            inspect_fields(&conversion, node, "headlight");
            inspect_children(&conversion, node);
            headlight = document_boolean(&conversion, node, "headlight");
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
    model->default_headlight = root_document && headlight;
    for (uint32_t i = 0; i < conversion.material_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        uint32_t index;
        status = sulfur_scene_add_material(model->scene, &conversion.materials[i], composition->images, composition->image_count, &index);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = publish_resources(&conversion);
    }
    free(conversion.materials);
    if (status != SULFUR_STATUS_SUCCESS) {
        if (diagnostic != NULL && diagnostic->kind == SULFUR_X3D_DIAGNOSTIC_NONE) {
            conversion_diagnostic(diagnostic, SULFUR_X3D_DIAGNOSTIC_STRUCTURE, failed_node, NULL, sulfur_status_string(status));
        }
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
    uint32_t depth;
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

static bool same_source(const char *left, const char *right)
{
    return left != NULL && right != NULL && strcmp(left, right) == 0;
}

static void inline_diagnostic(struct composition *composition, const struct inline_instance *instance,
    const sulfur_x3d_node *node, const char *reason, sulfur_x3d_diagnostic_kind kind)
{
    sulfur_x3d_scene_info *info = &composition->root->info;
    if (info->inline_failure_count++ == 0) {
        conversion_diagnostic(&info->first_inline_failure, kind, node, "url", reason);
        diagnostic_source(&info->first_inline_failure, instance->document);
    }
    if (info->unsupported_count++ == 0) {
        info->first_unsupported = info->first_inline_failure;
    }
}

static bool possible_xml(const sulfur_asset_resource *resource)
{
    const unsigned char *bytes = resource->data;
    size_t start = 0;
    if (resource->size >= 2 && ((bytes[0] == 0xff && bytes[1] == 0xfe) ||
        (bytes[0] == 0xfe && bytes[1] == 0xff) || (bytes[0] == 0 && bytes[1] == '<'))) {
        return true;
    }
    if (resource->size >= 3 && bytes[0] == 0xef && bytes[1] == 0xbb && bytes[2] == 0xbf) {
        start = 3;
    }
    while (start < resource->size && isspace(bytes[start])) {
        ++start;
    }
    return start < resource->size && bytes[start] == '<';
}

static sulfur_status prepare_inline_candidate(struct conversion *conversion, const struct inline_instance *parent,
    const sulfur_asset_resource *resource, const sulfur_asset_location *location, const char *reference,
    sulfur_x3d_document_diagnostic *diagnostic, sulfur_x3d **out)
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
                (same_source(identity, active) || same_source(location->resolved, active))) {
                conversion_diagnostic(diagnostic, SULFUR_X3D_DIAGNOSTIC_REFERENCE, NULL, NULL, "Recursive Inline inclusion");
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        for (sulfur_x3d *loaded = composition->root->next_document; loaded != NULL; loaded = loaded->next_document) {
            if (loaded->canonical_source && same_source(identity, loaded->source)) {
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
    if (!possible_xml(resource)) {
        conversion_diagnostic(diagnostic, SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED, NULL, NULL,
            "Unsupported Inline encoding (expected X3D XML)");
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_x3d_config config = *composition->config;
    config.limits.max_retained_bytes -= composition->parsed_bytes;
    const uint32_t available_nodes = limits->max_nodes - composition->nodes;
    if (config.limits.max_nodes > available_nodes) {
        config.limits.max_nodes = available_nodes;
    }
    sulfur_x3d_document *parsed = NULL;
    sulfur_status status = sulfur_x3d_document_load_memory(resource->data, resource->size, source,
        &config, diagnostic, &parsed);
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
    status = prepare_document(parsed, composition, false, diagnostic, &model);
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
    if (composition->root->info.unsupported_count == 0 && model->info.unsupported_count != 0) {
        composition->root->info.first_unsupported = model->info.first_unsupported;
    }
    composition->root->info.unsupported_count += model->info.unsupported_count;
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
        if (instance->depth >= limits->max_inline_depth || instance->depth >= X3D_SCENE_DEPTH - 1) {
            inline_diagnostic(composition, instance, node, "Inline depth limit exceeded", SULFUR_X3D_DIAGNOSTIC_LIMIT);
            continue;
        }
        sulfur_x3d *imported = NULL;
        char failures[192] = {0};
        size_t used = 0;
        sulfur_x3d_diagnostic_kind kind = SULFUR_X3D_DIAGNOSTIC_REFERENCE;
        for (size_t candidate = 0; candidate < urls->count; ++candidate) {
            const char *reference = urls->value.strings[candidate];
            sulfur_x3d_document_diagnostic diagnostic = {0};
            sulfur_asset_resource resource;
            sulfur_asset_location location;
            status = composition_resource(&conversion, node, candidate, composition->config->limits.max_bytes,
                &resource, &location);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = prepare_inline_candidate(&conversion, instance, &resource, &location, reference, &diagnostic,
                    &imported);
            }
            if (resource.release != NULL) {
                resource.release(resource.data, resource.user);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                const uint32_t definitions = sulfur_scene_definition_slots(imported->asset);
                const double ratio = imported->asset->unit_meters / model->asset->unit_meters;
                const double world_ratio = imported->asset->unit_meters / composition->root->asset->unit_meters;
                if (definitions <= limits->max_definitions - composition->definitions &&
                    ratio >= FLT_MIN && ratio <= FLT_MAX && world_ratio >= FLT_MIN && world_ratio <= FLT_MAX / 1000) {
                    composition->definitions += definitions;
                    break;
                }
                imported = NULL;
                status = SULFUR_STATUS_INVALID_RANGE;
            }
            if (status == SULFUR_STATUS_ALLOCATION_FAILED || status == SULFUR_STATUS_RESOURCE_BUSY) {
                return status;
            }
            if (diagnostic.kind != SULFUR_X3D_DIAGNOSTIC_NONE) {
                kind = diagnostic.kind;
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
            if (composition->requests >= limits->max_requests || composition->transferred >= limits->max_transfer_bytes) {
                break;
            }
        }
        if (imported == NULL) {
            inline_diagnostic(composition, instance, node, failures, kind);
            continue;
        }
        struct inline_instance *child = calloc(1, sizeof(*child));
        if (child == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        *child = (struct inline_instance){.parent = instance, .model = imported, .document = imported->imported_document,
            .depth = instance->depth + 1};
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
    uint32_t mesh_index = 0, material_index = 0, camera_index = 0, light_index = 0;
    const double root_units = composition->root->asset->unit_meters;
    for (sulfur_x3d *model = composition->root; model != NULL; model = model->next_document) {
        sulfur_status status = composition_status(composition);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        const sulfur_scene_asset *asset = model->asset;
        model->mesh_offset = mesh_index;
        model->material_offset = material_index;
        model->camera_offset = camera_index;
        model->light_offset = light_index;
        uint32_t index;
        for (uint32_t i = 0; i < asset->material_count; ++i) {
            status = sulfur_scene_add_material(scene, &asset->materials[i], composition->images,
                composition->image_count, &index);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
        for (struct x3d_mesh *mesh = model->meshes; mesh != NULL; mesh = mesh->next) {
            for (uint32_t i = 0; i < mesh->asset.material_count; ++i) {
                mesh->shared_materials[i] += material_index;
            }
        }
        for (uint32_t i = 0; i < asset->mesh_count; ++i) {
            sulfur_scene_mesh mesh = asset->meshes[i];
            mesh.geometry.image_count = composition->image_count;
            status = sulfur_scene_add_mesh(scene, &mesh, &index);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
        for (uint32_t i = 0; i < asset->camera_count; ++i) {
            sulfur_scene_camera camera = asset->cameras[i];
            const double scale = asset->unit_meters / root_units;
            camera.near_plane = (float)(camera.near_plane * scale);
            camera.far_plane = (float)(camera.far_plane * scale);
            status = sulfur_scene_add_camera(scene, &camera, &index);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
        for (uint32_t i = 0; i < asset->light_count; ++i) {
            sulfur_scene_light light = asset->lights[i];
            if (light.attenuation_unit_meters == asset->unit_meters) {
                light.attenuation_unit_meters = root_units;
            }
            status = sulfur_scene_add_light(scene, &light, &index);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
        mesh_index += asset->mesh_count;
        material_index += asset->material_count;
        camera_index += asset->camera_count;
        light_index += asset->light_count;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status publish_hierarchy(struct composition *composition, sulfur_scene *scene,
    struct inline_instance *instance, uint32_t parent)
{
    const sulfur_x3d *model = instance->model;
    const uint32_t count = sulfur_scene_definition_slots(model->asset);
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
            if (ratio != 1.0) {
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
    uint32_t definition, bool visible, bool *seen, uint32_t *occurrence, uint32_t *capacity)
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
    visible = visible && node->visible;
    const bool root_view = node->id == UINT64_MAX || (node->id >> 32) == 0;
    if ((visible || root_view) && !seen[definition] && node->camera != UINT32_MAX) {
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
        const sulfur_status status = collect_viewpoints(composition, scene, children[i], visible, seen, occurrence, capacity);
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
            status = collect_viewpoints(composition, scene, root->definitions[definition], true, seen, &occurrence, &capacity);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && model->default_view != UINT32_MAX) {
        uint32_t occurrence;
        status = sulfur_scene_instantiate(scene, root->definitions[model->default_view], UINT32_MAX, &occurrence);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = collect_viewpoints(composition, scene, root->definitions[model->default_view], true, seen, &occurrence, &capacity);
        }
    }
    free(seen);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (model->info.initial_viewpoint == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (model->default_headlight) {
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

sulfur_status sulfur_x3d_document_convert(const sulfur_x3d_document *document,
    sulfur_x3d_document_diagnostic *diagnostic, sulfur_x3d **out)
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
        .parsed_bytes = info->retained_bytes};
    composition.has_clock = clock_gettime(CLOCK_MONOTONIC, &composition.started) == 0;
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
    sulfur_status status = prepare_document(document, &composition, true, diagnostic, &model);
    struct inline_instance root = {.document = document, .model = model};
    sulfur_scene *scene = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        composition.root = composition.last = model;
        model->canonical_source = model->source != NULL;
        composition.geometry_bytes = model->geometry_bytes;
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
        status = sulfur_scene_set_unit_meters(scene, model->asset->unit_meters);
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
        model->font_cache = composition.font_cache;
        *out = model;
    } else {
        sulfur_scene_destroy(scene);
        sulfur_x3d_destroy(model);
        discard_images(&composition, 0, 0);
        free(composition.images);
        sulfur_font_cache_destroy(composition.font_cache);
        if (diagnostic != NULL && diagnostic->kind == SULFUR_X3D_DIAGNOSTIC_NONE) {
            conversion_diagnostic(diagnostic, status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
                SULFUR_X3D_DIAGNOSTIC_STRUCTURE, NULL, NULL, "Could not compose the X3D scene");
        }
        diagnostic_source(diagnostic, document);
    }
    return status;
}

static const sulfur_x3d *document_model(const sulfur_x3d *model, uint32_t document_index)
{
    while (model != NULL && model->document_index < document_index) {
        model = model->next_document;
    }
    return model != NULL && model->document_index == document_index ? model : NULL;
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

sulfur_status sulfur_x3d_select_viewpoint(const sulfur_x3d *model, sulfur_scene_instance *instance, uint32_t index)
{
    uint32_t occurrence;
    if (instance == NULL || model == NULL || sulfur_scene_instance_get_asset(instance) != model->asset ||
        sulfur_x3d_get_viewpoint(model, index, &occurrence) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = model->headlight == UINT32_MAX ? SULFUR_STATUS_SUCCESS :
        sulfur_scene_instance_set_parent(instance, model->headlight, occurrence);
    return status == SULFUR_STATUS_SUCCESS ? sulfur_scene_instance_update(instance) : status;
}
