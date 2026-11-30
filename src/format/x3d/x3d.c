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

enum element {
    X3D_ROOT, X3D_HEAD, X3D_META, X3D_SCENE, X3D_GROUP, X3D_TRANSFORM, X3D_SHAPE,
    X3D_APPEARANCE, X3D_MATERIAL, X3D_UNLIT, X3D_PHYSICAL,
    X3D_BOX, X3D_SPHERE, X3D_CYLINDER, X3D_CONE, X3D_DIRECTIONAL, X3D_VIEWPOINT, X3D_UNKNOWN, X3D_TWO_SIDED
};

struct x3d_mesh {
    struct x3d_mesh *next;
    sulfur_primitive_mesh *primitive;
    sulfur_mesh *explicit_mesh;
    sulfur_mesh_section sections[6];
    sulfur_mesh_material material;
    sulfur_mesh_asset asset;
    sulfur_mesh_material *local_materials;
    uint32_t *shared_materials;
    uint32_t first_shape, index;
    sulfur_vec3d origin;
    const char *geometry_type;
    bool solid, geometry_seen, appearance_seen, material_seen;
    bool rebased;
};

struct x3d_viewpoint {
    uint32_t occurrence, definition;
    char *description;
};

struct x3d_binding {
    sulfur_x3d_binding published;
    struct x3d_mesh *geometry;
    sulfur_x3d_material_texture *textures;
    uint32_t texture_count;
    uint32_t next_shape, root_definition;
    bool resource_ready;
};

struct sulfur_x3d {
    sulfur_scene *scene;
    const sulfur_scene_asset *asset;
    struct x3d_mesh *meshes;
    sulfur_x3d_scene_info info;
    struct x3d_viewpoint *viewpoints;
    uint32_t viewpoint_capacity, headlight;
    uint64_t geometry_bytes;
    struct x3d_binding *bindings;
    uint32_t binding_count;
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
    switch (type) {
    case X3D_BOX: {
        const sulfur_primitive_box_desc desc = {size.x, size.y, size.z, 1, 1, 1, SULFUR_BOX_ALL_FACES};
        return sulfur_primitive_box(&desc, NULL, mesh);
    }
    case X3D_SPHERE:
        return sulfur_primitive_sphere(radius, segments, segments / 2, NULL, mesh);
    case X3D_CYLINDER:
        return sulfur_primitive_cylinder(radius, height, segments, 1, surfaces, NULL, mesh);
    case X3D_CONE:
        return sulfur_primitive_cone(radius, height, segments, 1, surfaces, NULL, mesh);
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
    while (document->meshes != NULL) {
        struct x3d_mesh *mesh = document->meshes;
        document->meshes = mesh->next;
        sulfur_primitive_mesh_destroy(mesh->primitive);
        sulfur_mesh_destroy(mesh->explicit_mesh);
        free(mesh->local_materials);
        free(mesh->shared_materials);
        free(mesh);
    }
    for (uint32_t i = 0; i < document->info.viewpoint_count; ++i) {
        free(document->viewpoints[i].description);
    }
    free(document->viewpoints);
    for (uint32_t i = 0; i < document->binding_count; ++i) {
        struct x3d_binding *binding = &document->bindings[i];
        for (uint32_t t = 0; t < binding->texture_count; ++t) {
            free((void *)binding->textures[t].mapping);
        }
        free(binding->textures);
    }
    free(document->bindings);
    free((void *)document->info.title);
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

struct conversion {
    const sulfur_x3d_document *document;
    sulfur_x3d *model;
    sulfur_x3d_document_diagnostic *diagnostic;
    sulfur_mesh_material *materials;
    uint32_t material_count, material_capacity, default_material;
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

static void unsupported(struct conversion *conversion, const sulfur_x3d_node *node,
    const char *field, const char *reason)
{
    sulfur_x3d_scene_info *info = &conversion->model->info;
    if (info->unsupported_count++ == 0) {
        conversion_diagnostic(&info->first_unsupported, SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED, node, field, reason);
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
        unsupported(conversion, child, material_texture_fields[i].field, "Material texture sampling is deferred");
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

static sulfur_status add_material(struct conversion *conversion, const sulfur_mesh_material *description, uint32_t *index)
{
    sulfur_mesh_material *materials = grow(conversion->materials, conversion->material_count,
        &conversion->material_capacity, sizeof(*materials));
    if (materials == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    conversion->materials = materials;
    const sulfur_status status = sulfur_scene_add_material(conversion->model->scene, description, NULL, 0, index);
    if (status == SULFUR_STATUS_SUCCESS) materials[conversion->material_count++] = *description;
    return status;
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

static sulfur_status resolve_appearance(struct conversion *conversion, const sulfur_x3d_node *appearance,
    sulfur_x3d_binding *target)
{
    if (appearance == NULL) {
        target->coverage.alpha_cutoff = .5f;
        return resolve_material(conversion, NULL, &target->material, &target->back_material);
    }
    sulfur_x3d_binding *binding = &conversion->model->bindings[appearance->id].published;
    if (binding->appearance == UINT32_MAX) {
        const sulfur_x3d_document *document = conversion->document;
        const sulfur_x3d_node *front = NULL, *back = NULL;
        inspect_fields(conversion, appearance, "alphaMode alphaCutoff");
        sulfur_status status = appearance_coverage(conversion, appearance, &binding->coverage);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document, appearance->first_child);
             child != NULL; child = sulfur_x3d_get_node(document, child->next_sibling)) {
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
        binding->appearance = appearance->id;
    }
    target->material = binding->material;
    target->back_material = binding->back_material;
    target->appearance = binding->appearance;
    target->coverage = binding->coverage;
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

enum { X3D_GEOMETRY_ITEMS = 2000000, X3D_GEOMETRY_BYTES = 128 << 20, X3D_POLYGON_CORNERS = 65536 };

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
        inspect_fields(conversion, resolved, property_fields[kind]);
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
    const uint64_t available_bytes = X3D_GEOMETRY_BYTES - conversion->model->geometry_bytes;
    if (status == SULFUR_STATUS_SUCCESS && topology.count != 0 && available_bytes <= sizeof(*mesh)) {
        status = geometry_limit(conversion, node, NULL, "Generated X3D geometry exceeds 128 MiB");
    }
    if (status == SULFUR_STATUS_SUCCESS && topology.count != 0) {
        for (unsigned kind = 0; kind < X3D_PROPERTY_COUNT && status == SULFUR_STATUS_SUCCESS; ++kind) {
            status = pack_geometry_property(conversion, node, kind, &topology, face_count, &properties[kind], mesh);
        }
        if (status == SULFUR_STATUS_SUCCESS && ifs && properties[X3D_TEXCOORD].node == NULL) {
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
    sulfur_status status = type == NULL ? geometry_from_document(conversion, node, mesh) :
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
    if (status == SULFUR_STATUS_SUCCESS && mesh->asset.section_count != 0) {
        if (bytes > X3D_GEOMETRY_BYTES - conversion->model->geometry_bytes) {
            conversion_diagnostic(conversion->diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, node, NULL,
                "Generated X3D geometry exceeds 128 MiB");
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
    sulfur_mesh_destroy(mesh->explicit_mesh);
    free(mesh);
    return status;
}

static sulfur_status shape_resources(struct conversion *conversion, const sulfur_x3d_node *shape)
{
    const sulfur_x3d_document *document = conversion->document;
    const sulfur_x3d_node *geometry = NULL, *appearance = NULL;
    inspect_fields(conversion, shape, "bboxCenter bboxSize visible");
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document, shape->first_child); child != NULL;
         child = sulfur_x3d_get_node(document, child->next_sibling)) {
        if (primitive_type(child->type) != X3D_UNKNOWN || explicit_geometry(child->type) != NULL) {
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
        if (mesh != NULL) {
            binding->next_shape = mesh->first_shape;
            mesh->first_shape = shape->id;
        }
    }
    return status;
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
        if (binding->geometry != NULL) {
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
    const sulfur_status status =
        sulfur_quatd_from_axis_angle((sulfur_vec3d){values[0], values[1], values[2]}, values[3], rotation);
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

static sulfur_status spatial_definition(struct conversion *conversion, const sulfur_x3d_node *source,
    uint32_t depth, uint32_t *out)
{
    *out = UINT32_MAX;
    const bool shape = strcmp(source->type, "Shape") == 0;
    const bool transform = strcmp(source->type, "Transform") == 0;
    const bool collision = strcmp(source->type, "Collision") == 0;
    const bool group = strcmp(source->type, "Group") == 0 || collision;
    const bool viewpoint = strcmp(source->type, "Viewpoint") == 0;
    if (!shape && !transform && !group && !viewpoint) {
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
    definition.visible = document_boolean(conversion, node, "visible");
    sulfur_status status = bounds_hint(conversion, node, binding);
    if (status == SULFUR_STATUS_SUCCESS && transform) {
        status = spatial_transform(conversion, node, &definition);
    }
    sulfur_scene *scene = conversion->model->scene;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_add_definition(scene, &definition, &binding->definition);
    }
    if (status == SULFUR_STATUS_SUCCESS && shape) {
        status = shape_resources(conversion, node);
    } else if (status == SULFUR_STATUS_SUCCESS) {
        inspect_fields(conversion, node, transform ? "bboxCenter bboxSize visible center rotation scale scaleOrientation translation" :
            collision ? "bboxCenter bboxSize visible enabled" : "bboxCenter bboxSize visible");
        if (collision && document_boolean(conversion, node, "enabled")) {
            unsupported(conversion, node, "enabled", "Collision detection is unavailable in static scenes");
        }
        const sulfur_x3d_document *document = conversion->document;
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document, node->first_child);
             child != NULL && status == SULFUR_STATUS_SUCCESS; child = sulfur_x3d_get_node(document, child->next_sibling)) {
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
        camera.vertical_fov = document_number(conversion, node, "fieldOfView", camera.vertical_fov);
        if (!(camera.vertical_fov > 0 && camera.vertical_fov < SULFUR_MATH_PI_F32)) {
            return invalid_field(conversion, node, "fieldOfView", "Field of view must be between zero and pi");
        }
        occurrence.rest.translation = document_vector(conversion, node, "position", occurrence.rest.translation);
        const sulfur_x3d_field *rotation_field = sulfur_x3d_find_field(conversion->document, node->id, "orientation");
        if (rotation_field != NULL) {
            const double *axis_angle = rotation_field->value.numbers;
            const sulfur_vec3f axis = {(float)axis_angle[0], (float)axis_angle[1], (float)axis_angle[2]};
            if (axis_angle[3] != 0 && sulfur_quatf_from_axis_angle(axis, (float)axis_angle[3],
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

    uint32_t count = model->info.viewpoint_count;
    struct x3d_viewpoint *viewpoints = grow(model->viewpoints, count, &model->viewpoint_capacity, sizeof(*viewpoints));
    if (viewpoints == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    model->viewpoints = viewpoints;
    viewpoints[count].description = strdup(description);
    if (viewpoints[count].description == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    ++model->info.viewpoint_count;
    camera.name = viewpoints[count].description;
    occurrence.name = camera.name;
    viewpoints[count].occurrence = UINT32_MAX;
    status = sulfur_scene_add_camera(model->scene, &camera, &occurrence.camera);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_add_definition(model->scene, &occurrence, definition);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        viewpoints[count].definition = *definition;
    }
    if (status == SULFUR_STATUS_SUCCESS && node != NULL) {
        ++model->info.authored_viewpoint_count;
    }
    return status;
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
    const sulfur_x3d_info *info = sulfur_x3d_get_info(document);
    if (info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_x3d *model = calloc(1, sizeof(*model));
    if (model == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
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
                .coord = UINT32_MAX, .normal = UINT32_MAX, .color = UINT32_MAX, .texcoord = UINT32_MAX};
        }
    }
    struct conversion conversion = {.document = document, .model = model, .diagnostic = diagnostic,
        .default_material = UINT32_MAX};
    model->headlight = UINT32_MAX;
    sulfur_status status = sulfur_scene_create(NULL, &model->scene);
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_scene_limits limits = {.max_depth = X3D_SCENE_DEPTH, .max_occurrences = X3D_SCENE_OCCURRENCES};
        status = sulfur_scene_set_limits(model->scene, &limits);
    }
    bool background_set = false, navigation_set = false, headlight = true;
    const sulfur_x3d_node *failed_node = NULL;
    for (const sulfur_x3d_node *node = sulfur_x3d_get_node(document, info->first_node);
         node != NULL && status == SULFUR_STATUS_SUCCESS; node = sulfur_x3d_get_node(document, node->next_sibling)) {
        if (strcmp(node->type, "Shape") == 0 || strcmp(node->type, "Group") == 0 ||
            strcmp(node->type, "Transform") == 0 || strcmp(node->type, "Viewpoint") == 0 ||
            strcmp(node->type, "Collision") == 0) {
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
            if (sky != NULL && sky->count == 1) {
                model->info.background = document_vector(&conversion, node, "skyColor", (sulfur_vec3f){0});
            } else if (sky != NULL) {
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
    if (status == SULFUR_STATUS_SUCCESS) {
        status = publish_resources(&conversion);
    }
    for (const sulfur_x3d_node *node = sulfur_x3d_get_node(document, info->first_node);
         node != NULL && status == SULFUR_STATUS_SUCCESS; node = sulfur_x3d_get_node(document, node->next_sibling)) {
        const uint32_t root = model->bindings[node->id].root_definition;
        if (root == UINT32_MAX) {
            continue;
        }
        uint32_t occurrence;
        status = sulfur_scene_instantiate(model->scene, root, UINT32_MAX, &occurrence);
        if (status == SULFUR_STATUS_INVALID_RANGE) {
            conversion_diagnostic(diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, node, NULL,
                "Scene occurrence expansion limit exceeded");
        }
        if (status == SULFUR_STATUS_SUCCESS && model->info.viewpoint_count != 0 &&
            model->viewpoints[0].definition == root) {
            model->viewpoints[0].occurrence = occurrence;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && model->info.viewpoint_count == 0) {
        uint32_t definition;
        status = viewpoint_from_document(&conversion, NULL, &definition);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_instantiate(model->scene, definition, UINT32_MAX, &model->viewpoints[0].occurrence);
        }
    }
    free(conversion.materials);
    if (status == SULFUR_STATUS_SUCCESS && headlight) {
        sulfur_scene_light light = sulfur_scene_light_default(SULFUR_LIGHT_DIRECTIONAL);
        light.name = "X3D headlight";
        light.direction = (sulfur_vec3f){0, 0, -1};
        light.profile.color_encoding = SULFUR_COLOR_LINEAR;
        light.profile.ambient_mode = SULFUR_LIGHT_AMBIENT_INDEPENDENT;
        light.profile.ambient = 0;
        sulfur_scene_node occurrence = sulfur_scene_node_default();
        occurrence.id = UINT64_MAX - 1;
        occurrence.name = light.name;
        occurrence.parent = model->viewpoints[0].occurrence;
        status = sulfur_scene_add_light(model->scene, &light, &occurrence.light);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_add_node(model->scene, &occurrence, &model->headlight);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        if (diagnostic != NULL && diagnostic->kind == SULFUR_X3D_DIAGNOSTIC_NONE) {
            conversion_diagnostic(diagnostic, SULFUR_X3D_DIAGNOSTIC_STRUCTURE, failed_node, NULL, sulfur_status_string(status));
        }
        sulfur_x3d_destroy(model);
        return status;
    }
    model->asset = sulfur_scene_get_asset(model->scene);
    for (uint32_t i = 0; i < model->asset->node_count; ++i) {
        const uint32_t camera = model->asset->nodes[i].camera;
        if (camera != UINT32_MAX && model->viewpoints[camera].occurrence == UINT32_MAX) {
            model->viewpoints[camera].occurrence = i;
        }
    }
    *out = model;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_x3d_get_binding(const sulfur_x3d *model, uint32_t source_node, sulfur_x3d_binding *binding)
{
    if (model == NULL || binding == NULL || source_node >= model->binding_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t canonical = model->bindings[source_node].published.source_node;
    *binding = model->bindings[canonical].published;
    return SULFUR_STATUS_SUCCESS;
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

sulfur_status sulfur_x3d_get_viewpoint(const sulfur_x3d *model, uint32_t index, uint32_t *occurrence)
{
    if (model == NULL || index >= model->info.viewpoint_count || occurrence == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *occurrence = model->viewpoints[index].occurrence;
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
