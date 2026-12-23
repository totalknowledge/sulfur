#define _GNU_SOURCE
#include "x3d_internal.h"

#include <expat.h>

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
        const bool common = x3d_internal_token_in("DEF USE class id containerField",name);
        if (!common && (reused || !x3d_internal_token_in(fields[type],name))) {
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
    result = sulfur_mat4d_multiply(result,turned);
    result = sulfur_mat4d_multiply(result,orientation);
    result = sulfur_mat4d_multiply(result,sulfur_transform_scale_f64(scale));
    result = sulfur_mat4d_multiply(result,unorient);
    return sulfur_mat4d_multiply(result,sulfur_transform_translation_f64(sulfur_vec3d_scale(center,-1.)));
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
    uint32_t *roots = x3d_internal_grow(parser->roots,parser->root_count,&parser->root_capacity,sizeof(*roots));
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

static sulfur_status geometry(struct parser *parser, struct x3d_mesh *mesh, enum element type, const XML_Char **attributes)
{
    mesh->solid = boolean(parser,attributes,"solid",true);
    if (type == X3D_BOX) {
        sulfur_vec3d size = {2,2,2};
        vector(parser,attributes,"size",&size);
        return x3d_internal_make_primitive(type, (sulfur_vec3f){(float)size.x, (float)size.y, (float)size.z},
            0, 0, 32, 0, &mesh->primitive);
    }
    const float radius = scalar(parser,attributes,type == X3D_CONE ? "bottomRadius" : "radius",1.f,FLT_MIN,FLT_MAX);
    if (type == X3D_SPHERE) return x3d_internal_make_primitive(type, (sulfur_vec3f){0}, radius, 0, 32, 0, &mesh->primitive);
    const float height = scalar(parser,attributes,"height",2.f,FLT_MIN,FLT_MAX);
    const uint32_t surfaces = (boolean(parser,attributes,"side",true) ? SULFUR_REVOLVED_SIDE : 0U) |
        (boolean(parser,attributes,"bottom",true) ? SULFUR_REVOLVED_BOTTOM : 0U) |
        (type == X3D_CYLINDER && boolean(parser,attributes,"top",true) ? SULFUR_REVOLVED_TOP : 0U);
    if (surfaces == 0U) return SULFUR_STATUS_SUCCESS;
    return x3d_internal_make_primitive(type, (sulfur_vec3f){0}, radius, height, 32, surfaces, &mesh->primitive);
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
            struct definition *definitions = x3d_internal_grow(parser->definitions,parser->definition_count,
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

static void XMLCALL end(void *user, const XML_Char *name)
{
    struct parser *parser = user;
    if (parser->status != SULFUR_STATUS_SUCCESS || parser->depth == 0U) return;
    const struct element_frame frame = parser->stack[--parser->depth];
    struct x3d_mesh *mesh = frame.mesh;
    if (frame.type != X3D_SHAPE || frame.reused || mesh->primitive == NULL) return;
    sulfur_scene_mesh descriptor = {0};
    sulfur_status status = x3d_internal_describe_primitive(mesh, &descriptor);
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
