#define _GNU_SOURCE
#include "platform/platform_internal.h"
#ifndef _WIN32
#include <dlfcn.h>
#include <link.h>
#include <strings.h>
#include <unistd.h>
#endif
#include <sulfur/format/scene_document.h>
#include <sulfur/animation.h>
#include <sulfur/format/image.h>
#include <sulfur/scheduler_native.h>
#include "asset_io_internal.h"
#define SULFUR_X3D_SCENE_DOCUMENT
#include "x3d/fields_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include "input/input_codes.h"
#include <stdio.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

struct sulfur_scene_document {
    atomic_size_t references;
    sulfur_scene_document *owner;
    sulfur_scene_document_format format;
    sulfur_x3d *x3d;
    const sulfur_x3d_scene_document_api *x3d_api;
    sulfur_model *model;
    sulfur_x3d_configuration x3d_config;
    sulfur_asset_cache *asset_cache;
    bool retain_scripts;
    char *source;
};

struct scene_animation_playback {
    sulfur_animation_playback playback;
    float weight;
};

struct sulfur_scene_document_runtime {
    const sulfur_scene_document *document;
    sulfur_scene_instance *instance;
    sulfur_x3d_runtime *x3d;
    struct scene_animation_playback *animations;
    sulfur_animation_layer *layers;
    sulfur_scene_document_load *loads;
    uint32_t animation_count;
    bool layered;
    bool evaluation_pending;
    double time, start_time;
    float aspect;
};

struct sulfur_scene_document_load {
    sulfur_scene_document_runtime *runtime;
    sulfur_scene_document_load *next;
    sulfur_x3d_inline_job *job;
    const sulfur_x3d_scene_document_api *x3d_api;
    const sulfur_x3d_configuration *config;
    sulfur_scheduler_native_job *native_job;
    sulfur_scene_document_load_notify_function notify;
    void *notify_user;
    bool finished, published;
    sulfur_status status;
};

extern const sulfur_x3d_scene_document_api *sulfur_x3d_scene_document_adapter(void) __attribute__((weak));

#define SCENE_DOCUMENT_STRINGIFY_VALUE(value) #value
#define SCENE_DOCUMENT_STRINGIFY(value) SCENE_DOCUMENT_STRINGIFY_VALUE(value)

static const sulfur_x3d_scene_document_api *available_x3d(void)
{
    if (sulfur_x3d_scene_document_adapter != NULL) {
        return sulfur_x3d_scene_document_adapter();
    }
#ifdef _WIN32
    return NULL;
#else
    Dl_info info;
    struct link_map *library = NULL;
    if (!dladdr1((const void *)(uintptr_t)available_x3d, &info, (void **)&library, RTLD_DL_LINKMAP) ||
        library == NULL || library->l_name[0] == '\0') {
        return NULL;
    }
    void *module = dlopen("libsulfur-format-x3d.so." SCENE_DOCUMENT_STRINGIFY(SULFUR_SCENE_DOCUMENT_SDK_ABI),
        RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
    if (module == NULL) {
        return NULL;
    }
    void *symbol = dlsym(module, "sulfur_x3d_scene_document_adapter");
    const sulfur_x3d_scene_document_api *(*factory)(void);
    static_assert(sizeof(factory) == sizeof(symbol));
    memcpy(&factory, &symbol, sizeof(factory));
    const sulfur_x3d_scene_document_api *adapter = symbol != NULL ? factory() : NULL;
    (void)dlclose(module);
    return adapter;
#endif
}

void sulfur_scene_document_configuration_default(sulfur_scene_document_configuration *config)
{
    if (config != NULL) {
        *config = (sulfur_scene_document_configuration){.format = SULFUR_SCENE_DOCUMENT_AUTO};
    }
}

void sulfur_scene_document_runtime_configuration_default(sulfur_scene_document_runtime_configuration *config)
{
    if (config != NULL) {
        *config = (sulfur_scene_document_runtime_configuration){.animation = SULFUR_SCENE_DOCUMENT_NONE,
            .playback = {.speed = 1., .loop = true}};
    }
}

const char *sulfur_scene_document_format_name(sulfur_scene_document_format format)
{
    switch (format) {
    case SULFUR_SCENE_DOCUMENT_X3D: return "X3D";
    case SULFUR_SCENE_DOCUMENT_GLTF: return "glTF";
    case SULFUR_SCENE_DOCUMENT_GLB: return "GLB";
    case SULFUR_SCENE_DOCUMENT_OBJ: return "OBJ";
    case SULFUR_SCENE_DOCUMENT_FBX: return "FBX";
    case SULFUR_SCENE_DOCUMENT_AUTO: break;
    }
    return "unknown";
}

static bool contains(const char *bytes, size_t size, const char *text)
{
    const size_t length = strlen(text);
    for (size_t i = 0; length <= size && i <= size - length; ++i) {
        if (memcmp(bytes + i, text, length) == 0) {
            return true;
        }
    }
    return false;
}

static bool obj_statement(const char *line, size_t length)
{
    static const char *const keywords[] = {"v", "vt", "vn", "vp", "f", "l", "p", "o", "g", "s", "mtllib", "usemtl"};
    size_t word = 0;
    while (word < length && line[word] != ' ' && line[word] != '\t') {
        ++word;
    }
    for (size_t i = 0; i < sizeof(keywords) / sizeof(keywords[0]); ++i) {
        if (strlen(keywords[i]) == word && memcmp(line, keywords[i], word) == 0) {
            return true;
        }
    }
    return false;
}

static bool starts_obj(const char *bytes, size_t size)
{
    size_t i = 0;
    while (i < size) {
        while (i < size && (bytes[i] == ' ' || bytes[i] == '\t' || bytes[i] == '\r' || bytes[i] == '\n')) {
            ++i;
        }
        size_t end = i;
        while (end < size && bytes[end] != '\n' && bytes[end] != '\r') {
            if ((unsigned char)bytes[end] < 32U && bytes[end] != '\t') {
                return false;
            }
            ++end;
        }
        if (end > i && bytes[i] != '#') {
            return obj_statement(bytes + i, end - i);
        }
        i = end;
    }
    return false;
}

static sulfur_scene_document_format identify_suffix(const char *source)
{
    if (source == NULL) {
        return SULFUR_SCENE_DOCUMENT_AUTO;
    }
    const char *end = source + strcspn(source, "?#");
    const char *suffix = end;
    while (suffix > source && *suffix != '.' && suffix[-1] != '/') {
        --suffix;
    }
    if (suffix == end || *suffix != '.') {
        return SULFUR_SCENE_DOCUMENT_AUTO;
    }
    static const struct {
        const char *suffix;
        sulfur_scene_document_format format;
    } suffixes[] = {{".x3d", SULFUR_SCENE_DOCUMENT_X3D}, {".gltf", SULFUR_SCENE_DOCUMENT_GLTF},
        {".glb", SULFUR_SCENE_DOCUMENT_GLB}, {".obj", SULFUR_SCENE_DOCUMENT_OBJ}, {".fbx", SULFUR_SCENE_DOCUMENT_FBX}};
    for (size_t i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); ++i) {
        if ((size_t)(end - suffix) == strlen(suffixes[i].suffix) &&
            strncasecmp(suffix, suffixes[i].suffix, (size_t)(end - suffix)) == 0) {
            return suffixes[i].format;
        }
    }
    return SULFUR_SCENE_DOCUMENT_AUTO;
}

sulfur_status sulfur_scene_document_identify(const void *data, size_t size, const char *source,
    sulfur_scene_document_format *format)
{
    if (format == NULL || (data == NULL && size != 0U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *format = SULFUR_SCENE_DOCUMENT_AUTO;
    const char *bytes = data;
    static const char fbx_binary[] = "Kaydara FBX Binary  \0\x1a";
    if (size >= 4U && memcmp(bytes, "glTF", 4) == 0) {
        *format = SULFUR_SCENE_DOCUMENT_GLB;
        return SULFUR_STATUS_SUCCESS;
    }
    if (size >= sizeof(fbx_binary) && memcmp(bytes, fbx_binary, sizeof(fbx_binary)) == 0) {
        *format = SULFUR_SCENE_DOCUMENT_FBX;
        return SULFUR_STATUS_SUCCESS;
    }
    size_t first = size >= 3U && memcmp(bytes, "\xEF\xBB\xBF", 3) == 0 ? 3U : 0U;
    while (first < size && (bytes[first] == ' ' || bytes[first] == '\t' || bytes[first] == '\r' || bytes[first] == '\n')) {
        ++first;
    }
    const sulfur_scene_document_format suffix = identify_suffix(source);
    if ((size >= 2U && ((memcmp(bytes, "\xff\xfe", 2U) == 0) ||
        (memcmp(bytes, "\xfe\xff", 2U) == 0) || (bytes[0] == 0 && bytes[1] == '<'))) ||
        (first < size && bytes[first] == '<')) {
        *format = SULFUR_SCENE_DOCUMENT_X3D;
    } else if (first < size && bytes[first] == '{') {
        if (contains(bytes + first, size - first, "\"asset\"") || suffix == SULFUR_SCENE_DOCUMENT_GLTF) {
            *format = SULFUR_SCENE_DOCUMENT_GLTF;
        }
    } else if (contains(bytes, size, "FBXHeaderExtension:") || contains(bytes, size, "; FBX ")) {
        *format = SULFUR_SCENE_DOCUMENT_FBX;
    } else if (first < size && starts_obj(bytes + first, size - first)) {
        *format = SULFUR_SCENE_DOCUMENT_OBJ;
    } else if (size == 0U) {
        *format = suffix;
    }
    return *format != SULFUR_SCENE_DOCUMENT_AUTO ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_UNSUPPORTED;
}

static void diagnostic_text(char *destination, size_t capacity, const char *text)
{
    snprintf(destination, capacity, "%s", text != NULL ? text : "");
}

static sulfur_scene_document_diagnostic_kind x3d_kind(sulfur_x3d_diagnostic_kind kind)
{
    switch (kind) {
    case SULFUR_X3D_DIAGNOSTIC_NONE: return SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_NONE;
    case SULFUR_X3D_DIAGNOSTIC_IO:
    case SULFUR_X3D_DIAGNOSTIC_RESOURCE_DECODING:
    case SULFUR_X3D_DIAGNOSTIC_DEPENDENCY: return SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_RESOURCE;
    case SULFUR_X3D_DIAGNOSTIC_XML: return SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_SYNTAX;
    case SULFUR_X3D_DIAGNOSTIC_STRUCTURE:
    case SULFUR_X3D_DIAGNOSTIC_FIELD:
    case SULFUR_X3D_DIAGNOSTIC_REFERENCE:
    case SULFUR_X3D_DIAGNOSTIC_ROUTE:
    case SULFUR_X3D_DIAGNOSTIC_PROTOTYPE: return SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_STRUCTURE;
    case SULFUR_X3D_DIAGNOSTIC_LIMIT: return SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_LIMIT;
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
    case SULFUR_X3D_DIAGNOSTIC_SCRIPT_BINDING: return SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_UNSUPPORTED;
    case SULFUR_X3D_DIAGNOSTIC_CONVERSION:
    case SULFUR_X3D_DIAGNOSTIC_RENDERING: return SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_CONVERSION;
    case SULFUR_X3D_DIAGNOSTIC_SCRIPT_COMPILATION:
    case SULFUR_X3D_DIAGNOSTIC_SCRIPT_EXECUTION:
    case SULFUR_X3D_DIAGNOSTIC_SCRIPT_PERMISSION: return SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_SCRIPT;
    case SULFUR_X3D_DIAGNOSTIC_DEFERRED_EXECUTION:
    case SULFUR_X3D_DIAGNOSTIC_RUNTIME_UPDATE: return SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_RUNTIME;
    }
    return SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_STRUCTURE;
}

static void from_x3d(const sulfur_x3d_document_diagnostic *source, sulfur_status status,
    sulfur_scene_document_diagnostic *diagnostic)
{
    *diagnostic = (sulfur_scene_document_diagnostic){.format = SULFUR_SCENE_DOCUMENT_X3D,
        .kind = x3d_kind(source->kind), .status = status, .line = source->line, .column = source->column,
        .recovered = source->recovered};
    diagnostic_text(diagnostic->source, sizeof(diagnostic->source),
        source->effective_url[0] != '\0' ? source->effective_url : source->source);
    diagnostic_text(diagnostic->subject, sizeof(diagnostic->subject),
        source->node[0] != '\0' ? source->node : source->field);
    diagnostic_text(diagnostic->reason, sizeof(diagnostic->reason), source->reason);
}

static sulfur_scene_document_diagnostic_kind status_kind(sulfur_status status)
{
    switch (status) {
    case SULFUR_STATUS_TRANSFER_FAILED: return SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_RESOURCE;
    case SULFUR_STATUS_INVALID_RANGE: return SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_LIMIT;
    case SULFUR_STATUS_UNSUPPORTED: return SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_UNSUPPORTED;
    default: return SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_SYNTAX;
    }
}

static sulfur_scene_document_diagnostic_kind fbx_kind(sulfur_fbx_diagnostic_kind kind, sulfur_status status)
{
    switch (kind) {
    case SULFUR_FBX_DIAGNOSTIC_PARSER: return SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_SYNTAX;
    case SULFUR_FBX_DIAGNOSTIC_UNSUPPORTED: return SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_UNSUPPORTED;
    case SULFUR_FBX_DIAGNOSTIC_RESOURCE: return SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_RESOURCE;
    case SULFUR_FBX_DIAGNOSTIC_GEOMETRY:
    case SULFUR_FBX_DIAGNOSTIC_SKELETON:
    case SULFUR_FBX_DIAGNOSTIC_ANIMATION: return SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_CONVERSION;
    case SULFUR_FBX_DIAGNOSTIC_LIMIT: return SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_LIMIT;
    case SULFUR_FBX_DIAGNOSTIC_NONE: break;
    }
    return status_kind(status);
}

static sulfur_scene_document_diagnostic_kind gltf_kind(sulfur_gltf_diagnostic_kind kind, sulfur_status status)
{
    switch (kind) {
    case SULFUR_GLTF_DIAGNOSTIC_JSON:
    case SULFUR_GLTF_DIAGNOSTIC_CONTAINER: return SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_SYNTAX;
    case SULFUR_GLTF_DIAGNOSTIC_VERSION:
    case SULFUR_GLTF_DIAGNOSTIC_EXTENSION: return SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_UNSUPPORTED;
    case SULFUR_GLTF_DIAGNOSTIC_STRUCTURE:
    case SULFUR_GLTF_DIAGNOSTIC_BUFFER_VIEW:
    case SULFUR_GLTF_DIAGNOSTIC_ACCESSOR: return SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_STRUCTURE;
    case SULFUR_GLTF_DIAGNOSTIC_RESOURCE: return SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_RESOURCE;
    case SULFUR_GLTF_DIAGNOSTIC_CONVERSION: return SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_CONVERSION;
    case SULFUR_GLTF_DIAGNOSTIC_NONE: break;
    }
    return status_kind(status);
}

static void from_model(const sulfur_model_diagnostic *source, sulfur_scene_document_format format,
    sulfur_status status, const char *name, sulfur_scene_document_diagnostic *diagnostic)
{
    *diagnostic = (sulfur_scene_document_diagnostic){.format = format, .status = status};
    switch (format) {
    case SULFUR_SCENE_DOCUMENT_OBJ:
        diagnostic->kind = status_kind(status);
        diagnostic->line = source->obj.line;
        diagnostic_text(diagnostic->source, sizeof(diagnostic->source), source->obj.file);
        diagnostic_text(diagnostic->reason, sizeof(diagnostic->reason), source->obj.reason);
        break;
    case SULFUR_SCENE_DOCUMENT_FBX:
        diagnostic->kind = fbx_kind(source->fbx.kind, status);
        diagnostic_text(diagnostic->source, sizeof(diagnostic->source), source->fbx.file);
        diagnostic_text(diagnostic->reason, sizeof(diagnostic->reason), source->fbx.reason);
        break;
    default: {
        const sulfur_asset_diagnostic *asset = &source->gltf.asset;
        diagnostic->kind = asset->kind == SULFUR_ASSET_RESOURCE_LIMIT || asset->kind == SULFUR_ASSET_AGGREGATE_LIMIT ?
            SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_LIMIT : gltf_kind(source->gltf.kind, status);
        diagnostic_text(diagnostic->source, sizeof(diagnostic->source),
            asset->effective[0] != '\0' ? asset->effective : asset->resolved[0] != '\0' ? asset->resolved : asset->source);
        const char *subject = source->gltf.kind == SULFUR_GLTF_DIAGNOSTIC_EXTENSION && asset->reference[0] != '\0' ?
            asset->reference : source->gltf.property;
        diagnostic_text(diagnostic->subject, sizeof(diagnostic->subject), subject);
        diagnostic_text(diagnostic->reason, sizeof(diagnostic->reason), asset->reason);
        break;
    }
    }
    if (diagnostic->source[0] == '\0') {
        diagnostic_text(diagnostic->source, sizeof(diagnostic->source), name);
    }
}

static void finish_diagnostic(sulfur_scene_document_diagnostic *diagnostic, sulfur_status status)
{
    if (diagnostic != NULL && status != SULFUR_STATUS_SUCCESS && diagnostic->reason[0] == '\0') {
        diagnostic->status = status;
        diagnostic_text(diagnostic->reason, sizeof(diagnostic->reason), sulfur_status_string(status));
    }
}

static bool has_resolver(const sulfur_scene_document_configuration *config)
{
    return config != NULL && (config->resolver.relative != NULL || config->resolver.path != NULL);
}

static sulfur_status load_x3d(const void *data, size_t size, const char *name, bool file,
    const sulfur_scene_document_configuration *config, sulfur_scene_document_diagnostic *diagnostic,
    sulfur_scene_document *document)
{
    document->x3d_api = available_x3d();
    if (document->x3d_api == NULL) {
        if (diagnostic != NULL) {
            diagnostic->kind = SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_UNSUPPORTED;
            diagnostic_text(diagnostic->source, sizeof(diagnostic->source), name);
            diagnostic_text(diagnostic->reason, sizeof(diagnostic->reason), "X3D scene adapter is unavailable");
        }
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_x3d_configuration *x3d = &document->x3d_config;
    if (config != NULL && config->x3d != NULL) {
        *x3d = *config->x3d;
    } else {
        document->x3d_api->config_default(x3d);
    }
    if (has_resolver(config)) {
        x3d->resolve = config->resolver.path;
        x3d->resolve_relative = config->resolver.relative;
        x3d->resolve_user = config->resolver.user;
    }
    if (config != NULL && config->cancelled != NULL) {
        x3d->cancelled = config->cancelled;
        x3d->cancel_user = config->cancel_user;
    }
    x3d->enable_scripts = document->retain_scripts;
    x3d->frame_default_viewpoint = true;
    sulfur_x3d_document_diagnostic details = {0};
    sulfur_x3d_document *parsed = NULL;
    sulfur_status status = file ? document->x3d_api->document_load_file(name, x3d, &details, &parsed) :
        document->x3d_api->document_load_memory(data, size, name, x3d, &details, &parsed);
    if (status == SULFUR_STATUS_SUCCESS) {
        *x3d = *document->x3d_api->get_config(parsed);
        status = document->x3d_api->document_convert(parsed, &details, &document->x3d);
    }
    document->x3d_api->document_destroy(parsed);
    if (status != SULFUR_STATUS_SUCCESS && diagnostic != NULL) {
        from_x3d(&details, status, diagnostic);
    }
    return status;
}

static sulfur_status load_model(const void *data, size_t size, const char *name, bool file,
    const sulfur_scene_document_configuration *config, sulfur_scene_document_diagnostic *diagnostic,
    sulfur_scene_document *document)
{
    static const sulfur_model_format formats[] = {
        [SULFUR_SCENE_DOCUMENT_GLTF] = SULFUR_MODEL_GLTF, [SULFUR_SCENE_DOCUMENT_GLB] = SULFUR_MODEL_GLB,
        [SULFUR_SCENE_DOCUMENT_OBJ] = SULFUR_MODEL_OBJ, [SULFUR_SCENE_DOCUMENT_FBX] = SULFUR_MODEL_FBX};
    sulfur_model_configuration model = {0};
    if (config != NULL && config->model != NULL) {
        model = *config->model;
    }
    model.format = formats[document->format];
    if (has_resolver(config)) {
        model.resolve = config->resolver.path;
        model.resolve_relative = config->resolver.relative;
        model.resolve_user = config->resolver.user;
    }
    sulfur_gltf_configuration gltf;
    if (config != NULL && config->cancelled != NULL) {
        if (model.gltf != NULL) {
            gltf = *model.gltf;
        } else {
            sulfur_gltf_configuration_default(&gltf);
        }
        gltf.cancelled = config->cancelled;
        gltf.cancel_user = config->cancel_user;
        model.gltf = &gltf;
    }
    sulfur_model_diagnostic details = {0};
    const sulfur_status status = file ? sulfur_model_load_file(name, &model, &details, &document->model) :
        sulfur_model_load_memory(data, size, name, &model, &details, &document->model);
    if (status != SULFUR_STATUS_SUCCESS && diagnostic != NULL) {
        from_model(&details, document->format, status, name, diagnostic);
    }
    return status;
}

static sulfur_status load(const void *data, size_t size, const char *name, bool file,
    sulfur_scene_document_format format, const sulfur_scene_document_configuration *config,
    sulfur_scene_document_diagnostic *diagnostic, sulfur_scene_document **out)
{
    if (config != NULL && config->cancelled != NULL && config->cancelled(config->cancel_user)) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_scene_document *document = calloc(1, sizeof(*document));
    if (document == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    atomic_init(&document->references, 1U);
    document->format = format;
    document->retain_scripts = config != NULL && config->retain_scripts;
    if (name != NULL && (document->source = strdup(name)) == NULL) {
        sulfur_scene_document_destroy(document);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    asset_load_scope scope = {0};
    const bool owner = asset_scope_begin(&scope);
    sulfur_status status = format == SULFUR_SCENE_DOCUMENT_X3D ?
        load_x3d(data, size, name, file, config, diagnostic, document) :
        load_model(data, size, name, file, config, diagnostic, document);
    asset_scope_end(&scope, owner);
    if (status == SULFUR_STATUS_SUCCESS && config != NULL && config->cancelled != NULL &&
        config->cancelled(config->cancel_user)) {
        status = SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_scene_document_destroy(document);
        return status;
    }
    *out = document;
    return SULFUR_STATUS_SUCCESS;
}

struct scene_document_request {
    const sulfur_asset_resource *resource;
    const char *source;
    bool file;
    sulfur_scene_document_format format;
    const sulfur_scene_document_configuration *config;
    sulfur_scene_document_diagnostic *diagnostic;
};

static size_t cached_scene_bytes(const sulfur_scene_document *document, size_t source_size)
{
    const sulfur_scene_asset *scene = sulfur_scene_document_get_scene(document);
    size_t bytes = sizeof(*document);
    const sulfur_gltf_scene_sources *gltf = sulfur_model_get_gltf_sources(document->model);
    const size_t resources[] = {
        source_size,
        gltf != NULL ? gltf->accounted_bytes : 0U,
        scene->node_count * sizeof(*scene->nodes),
        sulfur_scene_definition_slots(scene) * sizeof(*scene->nodes),
        scene->mesh_count * sizeof(*scene->meshes),
        scene->camera_count * sizeof(*scene->cameras),
        scene->light_count * sizeof(*scene->lights),
        scene->material_count * sizeof(*scene->materials),
        scene->clip_count * sizeof(*scene->clips),
        scene->material_image_count * sizeof(*scene->material_images)
    };
    for (size_t i = 0; i < sizeof(resources) / sizeof(*resources); ++i) {
        if (!asset_charge(&bytes, resources[i], SIZE_MAX)) {
            return SIZE_MAX;
        }
    }
    for (uint32_t i = 0; i < scene->mesh_count; ++i) {
        const sulfur_scene_mesh *source = &scene->meshes[i];
        const sulfur_mesh_asset *mesh = &source->geometry;
        const size_t mesh_bytes[] = {
            mesh->vertex_count * (2U * sizeof(sulfur_vec3f) + sizeof(sulfur_vec2f) +
                2U * sizeof(sulfur_vec4f) + sizeof(float)),
            mesh->index_count * sizeof(*mesh->indices),
            mesh->section_count * sizeof(*mesh->sections),
            mesh->material_count * sizeof(*mesh->materials),
            mesh->image_count * sizeof(*mesh->images)
        };
        for (size_t j = 0; j < sizeof(mesh_bytes) / sizeof(*mesh_bytes); ++j) {
            if (!asset_charge(&bytes, mesh_bytes[j], SIZE_MAX)) {
                return SIZE_MAX;
            }
        }
        for (uint32_t j = 0; j < mesh->attribute_set_count; ++j) {
            const sulfur_mesh_attribute_set *set = &mesh->attribute_sets[j];
            if (!asset_charge(&bytes, sizeof(*set), SIZE_MAX) ||
                !asset_charge(&bytes, mesh->vertex_count * sizeof(sulfur_vec4f), SIZE_MAX)) {
                return SIZE_MAX;
            }
        }
        for (uint32_t j = 0; j < mesh->image_count; ++j) {
            const sulfur_image *image = mesh->images[j].image;
            if (image != NULL && !sulfur_image_charge_retention(image, 0U, SIZE_MAX, &bytes)) {
                return SIZE_MAX;
            }
        }
        if (source->skin != NULL &&
            (!asset_charge(&bytes, source->skin->joint_count * sizeof(*source->skin->joints), SIZE_MAX) ||
             !asset_charge(&bytes, source->skin->influence_count * sizeof(*source->skin->influences), SIZE_MAX) ||
             !asset_charge(&bytes, ((size_t)mesh->vertex_count + 1U) * sizeof(*source->skin->first_influence), SIZE_MAX))) {
            return SIZE_MAX;
        }
        for (uint32_t j = 0; j < source->morph_count; ++j) {
            const sulfur_scene_morph *morph = &source->morphs[j];
            const size_t shape = sizeof(*morph->shapes) + mesh->vertex_count * 3U * sizeof(sulfur_vec3f);
            if (!asset_charge(&bytes, sizeof(*morph), SIZE_MAX) || morph->shape_count > (SIZE_MAX - bytes) / shape ||
                !asset_charge(&bytes, morph->shape_count * shape, SIZE_MAX)) {
                return SIZE_MAX;
            }
        }
    }
    for (uint32_t i = 0; i < scene->material_image_count; ++i) {
        const sulfur_image *image = scene->material_images[i].image;
        if (image != NULL && !sulfur_image_charge_retention(image, 0U, SIZE_MAX, &bytes)) {
            return SIZE_MAX;
        }
    }
    for (uint32_t i = 0; i < scene->clip_count; ++i) {
        const sulfur_animation_clip *clip = &scene->clips[i];
        if (!asset_charge(&bytes, clip->track_count * sizeof(*clip->tracks), SIZE_MAX)) {
            return SIZE_MAX;
        }
        for (uint32_t j = 0; j < clip->track_count; ++j) {
            const sulfur_animation_track *track = &clip->tracks[j];
            if (!asset_charge(&bytes, track->key_count * sizeof(*track->keys), SIZE_MAX)) {
                return SIZE_MAX;
            }
        }
    }
    return bytes;
}

static sulfur_status create_cached_scene(void *user, void **object, size_t *bytes)
{
    const struct scene_document_request *request = user;
    sulfur_scene_document *document;
    const sulfur_asset_resource *previous = asset_cache_set_document_source(request->resource);
    const sulfur_status status = load(request->resource->data, request->resource->size, request->source,
        request->file, request->format, request->config, request->diagnostic, &document);
    asset_cache_set_document_source(previous);
    if (status == SULFUR_STATUS_SUCCESS) {
        *bytes = cached_scene_bytes(document, request->resource->size);
        *object = document;
    }
    return status;
}

static sulfur_status retain_cached_scene(const void *object, void **reference)
{
    sulfur_scene_document *document = (sulfur_scene_document *)object;
    atomic_fetch_add_explicit(&document->references, 1U, memory_order_relaxed);
    *reference = document;
    return SULFUR_STATUS_SUCCESS;
}

static void release_cached_scene(void *object)
{
    sulfur_scene_document_destroy(object);
}

static bool shared_scene_config(const sulfur_scene_document_configuration *config)
{
    return config == NULL || (config->resolver.relative == NULL && config->resolver.path == NULL &&
        config->cancelled == NULL && config->x3d == NULL && config->model == NULL);
}

static sulfur_status load_cached_scene(const sulfur_asset_resource *resource, const char *name, bool file,
    sulfur_scene_document_format format, const sulfur_scene_document_configuration *config,
    sulfur_scene_document_diagnostic *diagnostic, sulfur_scene_document **out)
{
    const char *source = name != NULL ? name : "";
    const size_t key_size = strlen(source) + 65U;
    char *key = malloc(key_size);
    if (key == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    snprintf(key, key_size, "scene:%u:%d:%d:%d:%s", (unsigned)format, file,
        config != NULL && config->retain_scripts, asset_scope_allows_network(), source);
    struct scene_document_request request = {resource, name, file, format, config, diagnostic};
    const asset_cache_derivation derivation = {.create = create_cached_scene, .retain = retain_cached_scene,
        .release = release_cached_scene, .track_resources = true};
    void *object = NULL;
    const sulfur_status status = asset_cache_derive(resource, key, &derivation, &request, &object);
    free(key);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_scene_document *owner = object;
    sulfur_scene_document *handle = malloc(sizeof(*handle));
    if (handle == NULL) {
        sulfur_scene_document_destroy(owner);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *handle = (sulfur_scene_document){.owner = owner, .format = owner->format, .x3d = owner->x3d,
        .x3d_api = owner->x3d_api, .model = owner->model, .x3d_config = owner->x3d_config,
        .asset_cache = asset_cache_capture(), .retain_scripts = owner->retain_scripts, .source = owner->source};
    atomic_init(&handle->references, 1U);
    *out = handle;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status select_format(const void *data, size_t size, const char *name,
    const sulfur_scene_document_configuration *config, sulfur_scene_document_diagnostic *diagnostic,
    sulfur_scene_document_format *format)
{
    *format = config != NULL ? config->format : SULFUR_SCENE_DOCUMENT_AUTO;
    if ((unsigned)*format > SULFUR_SCENE_DOCUMENT_FBX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (*format != SULFUR_SCENE_DOCUMENT_AUTO) {
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_status status = sulfur_scene_document_identify(data, size, name, format);
    if (status != SULFUR_STATUS_SUCCESS && diagnostic != NULL) {
        *diagnostic = (sulfur_scene_document_diagnostic){.kind = SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_IDENTIFICATION,
            .status = status};
        diagnostic_text(diagnostic->source, sizeof(diagnostic->source), name);
        diagnostic_text(diagnostic->reason, sizeof(diagnostic->reason),
            "unrecognized scene format (expected X3D XML, glTF, GLB, OBJ or FBX)");
    }
    return status;
}

sulfur_status sulfur_scene_document_load_memory(const void *data, size_t size, const char *source,
    const sulfur_scene_document_configuration *config, sulfur_scene_document_diagnostic *diagnostic,
    sulfur_scene_document **document)
{
    if (diagnostic != NULL) {
        *diagnostic = (sulfur_scene_document_diagnostic){0};
    }
    if (document == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *document = NULL;
    if (data == NULL || size == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_scene_document_format format;
    sulfur_status status = select_format(data, size, source, config, diagnostic, &format);
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_asset_resource *resource = asset_cache_document_source(data, size);
        if (resource != NULL && shared_scene_config(config)) {
            status = load_cached_scene(resource, source, false, format, config, diagnostic, document);
        } else {
            status = load(data, size, source, false, format, config, diagnostic, document);
            if (status == SULFUR_STATUS_SUCCESS) {
                (*document)->asset_cache = asset_cache_capture();
            }
        }
    }
    finish_diagnostic(diagnostic, status);
    return status;
}

sulfur_status sulfur_scene_document_load_file(const char *path, const sulfur_scene_document_configuration *config,
    sulfur_scene_document_diagnostic *diagnostic, sulfur_scene_document **document)
{
    if (diagnostic != NULL) {
        *diagnostic = (sulfur_scene_document_diagnostic){0};
    }
    if (document == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *document = NULL;
    if (path == NULL || *path == '\0') {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (asset_location_is_uri(path)) {
        return sulfur_scene_document_load_location(path, config, diagnostic, document);
    }
    char prefix[4096];
    ssize_t count = 0;
    if (config == NULL || config->format == SULFUR_SCENE_DOCUMENT_AUTO) {
        const int descriptor = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
        if (descriptor >= 0) {
            do {
                count = read(descriptor, prefix, sizeof(prefix));
            } while (count < 0 && errno == EINTR);
            close(descriptor);
        }
        if (descriptor < 0 || count < 0) {
            if (diagnostic != NULL) {
                *diagnostic = (sulfur_scene_document_diagnostic){.kind = SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_RESOURCE,
                    .status = SULFUR_STATUS_TRANSFER_FAILED};
                diagnostic_text(diagnostic->source, sizeof(diagnostic->source), path);
                diagnostic_text(diagnostic->reason, sizeof(diagnostic->reason), strerror(errno));
            }
            return SULFUR_STATUS_TRANSFER_FAILED;
        }
    }
    sulfur_scene_document_format format;
    sulfur_status status = select_format(prefix, (size_t)count, path, config, diagnostic, &format);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_asset_resource resource = {0};
        sulfur_asset_location location;
        if (asset_cache_active() && shared_scene_config(config) &&
            asset_load_location(path, 256U << 20, NULL, &resource, &location) == SULFUR_STATUS_SUCCESS) {
            status = load_cached_scene(&resource, path, true, format, config, diagnostic, document);
            sulfur_asset_resource_release(&resource);
        } else {
            status = load(NULL, 0U, path, true, format, config, diagnostic, document);
            if (status == SULFUR_STATUS_SUCCESS) {
                (*document)->asset_cache = asset_cache_capture();
            }
        }
    }
    finish_diagnostic(diagnostic, status);
    return status;
}

sulfur_status sulfur_scene_load(const char *location, sulfur_scene_document **document)
{
    return sulfur_scene_document_load_location(location, NULL, NULL, document);
}

sulfur_status sulfur_scene_document_load_location(const char *location, const sulfur_scene_document_configuration *config,
    sulfur_scene_document_diagnostic *diagnostic, sulfur_scene_document **document)
{
    if (!asset_location_is_uri(location)) {
        asset_load_scope scope = {.network_references = true};
        const bool owner = asset_scope_begin(&scope);
        const sulfur_status status = sulfur_scene_document_load_file(location, config, diagnostic, document);
        asset_scope_end(&scope, owner);
        return status;
    }
    if (diagnostic != NULL) {
        *diagnostic = (sulfur_scene_document_diagnostic){0};
    }
    if (document == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *document = NULL;
    if (strncasecmp(location, "file:", 5) == 0) {
        char *path;
        sulfur_status status = asset_file_uri_path(location, &path);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_document_load_location(path, config, diagnostic, document);
        }
        free(path);
        return status;
    }

    size_t limit = 256U << 20;
    if (config != NULL && config->format == SULFUR_SCENE_DOCUMENT_X3D) {
        const sulfur_x3d_scene_document_api *adapter = available_x3d();
        if (adapter != NULL) {
            sulfur_x3d_configuration defaults;
            adapter->config_default(&defaults);
            limit = config->x3d != NULL && config->x3d->limits.max_bytes != 0 ?
                config->x3d->limits.max_bytes : defaults.limits.max_bytes;
        }
    }
    const asset_deadline deadline = asset_deadline_start(0, config != NULL ? config->cancelled : NULL,
        config != NULL ? config->cancel_user : NULL);
    asset_load_scope scope = {.deadline = &deadline};
    const bool owner = asset_scope_begin(&scope);
    sulfur_asset_resource resource;
    sulfur_asset_location identity;
    const bool explicit_resolver = config != NULL &&
        (config->resolver.relative != NULL || config->resolver.path != NULL);
    sulfur_status status = explicit_resolver ?
        asset_resolve(NULL, location, limit, false, config->resolver.relative, config->resolver.path,
            config->resolver.user, &resource, &identity, NULL) :
        asset_load_location(location, limit, &deadline, &resource, &identity);
    if (status == SULFUR_STATUS_SUCCESS) {
        const char *source = identity.effective != NULL ? identity.effective :
            identity.resolved != NULL ? identity.resolved : location;
        const sulfur_asset_resource *previous = asset_cache_set_document_source(&resource);
        status = sulfur_scene_document_load_memory(resource.data, resource.size, source, config,
            diagnostic, document);
        asset_cache_set_document_source(previous);
    } else if (diagnostic != NULL) {
        diagnostic->kind = SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_RESOURCE;
        diagnostic->status = status;
        diagnostic_text(diagnostic->source, sizeof(diagnostic->source),
            identity.failure_url[0] != '\0' ? identity.failure_url : location);
        diagnostic_text(diagnostic->reason, sizeof(diagnostic->reason), identity.failure_reason);
    }
    sulfur_asset_resource_release(&resource);
    asset_scope_end(&scope, owner);
    finish_diagnostic(diagnostic, status);
    return status;
}

const sulfur_scene_asset *sulfur_scene_document_get_scene(const sulfur_scene_document *document)
{
    if (document == NULL) {
        return NULL;
    }
    return document->x3d != NULL ? document->x3d_api->get_scene(document->x3d) : sulfur_model_get_scene(document->model);
}

sulfur_status sulfur_scene_document_visit_physics(const sulfur_scene_document *document,
    const sulfur_scene_document_physics_visitor *visitor, sulfur_scene_document_diagnostic *diagnostic)
{
    if (document == NULL || visitor == NULL || visitor->collection == NULL || visitor->body == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (diagnostic != NULL) {
        *diagnostic = (sulfur_scene_document_diagnostic){0};
    }
    if (document->x3d == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_x3d_document_diagnostic details = {0};
    const sulfur_status status = document->x3d_api->visit_physics(document->x3d, visitor, &details);
    if (diagnostic != NULL && status != SULFUR_STATUS_SUCCESS) {
        from_x3d(&details, status, diagnostic);
    }
    return status;
}

static bool is_viewpoint(const sulfur_scene_asset *asset, uint32_t occurrence)
{
    return asset->nodes[occurrence].camera != UINT32_MAX && sulfur_scene_occurrence_exists(asset, occurrence);
}

static uint32_t model_viewpoint(const sulfur_scene_asset *asset, uint32_t index)
{
    for (uint32_t occurrence = 0; occurrence < asset->node_count; ++occurrence) {
        if (is_viewpoint(asset, occurrence) && index-- == 0U) {
            return occurrence;
        }
    }
    return UINT32_MAX;
}

static uint32_t model_initial_occurrence(const sulfur_scene_asset *asset)
{
    const uint32_t bound = asset->initial_bindings[SULFUR_SCENE_BIND_VIEWPOINT];
    return bound != 0U ? bound - 1U : model_viewpoint(asset, 0U);
}

sulfur_status sulfur_scene_document_get_information(const sulfur_scene_document *document, sulfur_scene_document_information *info)
{
    if (document == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_scene_asset *asset = sulfur_scene_document_get_scene(document);
    *info = (sulfur_scene_document_information){.format = document->format, .source = document->source,
        .initial_viewpoint = SULFUR_SCENE_DOCUMENT_NONE, .animation_count = asset->clip_count,
        .interactive = asset->clip_count != 0U};
    if (document->x3d != NULL) {
        const sulfur_x3d_scene_information *scene = document->x3d_api->get_scene_info(document->x3d);
        info->title = scene->title != NULL && scene->title[0] != '\0' ? scene->title : NULL;
        info->viewpoint_count = scene->viewpoint_count;
        info->initial_viewpoint = scene->viewpoint_count != 0U ? scene->initial_viewpoint : SULFUR_SCENE_DOCUMENT_NONE;
        info->diagnostic_count = scene->diagnostic_count;
        info->omitted_diagnostic_count = scene->dropped_diagnostic_count;
        info->interactive = info->interactive || document->x3d_api->route_count(document->x3d) != 0U;
        for (uint32_t i = 0; i < asset->node_count && !info->interactive; ++i) {
            info->interactive = asset->nodes[i].time_sensor != NULL;
        }
        return SULFUR_STATUS_SUCCESS;
    }
    const uint32_t initial = model_initial_occurrence(asset);
    for (uint32_t occurrence = 0; occurrence < asset->node_count; ++occurrence) {
        if (occurrence == initial) {
            info->initial_viewpoint = info->viewpoint_count;
        }
        info->viewpoint_count += is_viewpoint(asset, occurrence);
    }
    if (info->viewpoint_count == 0U) {
        info->viewpoint_count = 1U;
        info->initial_viewpoint = 0U;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_document_get_diagnostic(const sulfur_scene_document *document, size_t index,
    sulfur_scene_document_diagnostic *diagnostic)
{
    if (document == NULL || diagnostic == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_x3d_scene_information *scene = document->x3d != NULL ? document->x3d_api->get_scene_info(document->x3d) : NULL;
    if (scene == NULL || index >= scene->diagnostic_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    from_x3d(&scene->diagnostics[index], SULFUR_STATUS_SUCCESS, diagnostic);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_document_instance_create(const sulfur_scene_document *document,
    sulfur_scene_instance **instance)
{
    if (instance == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *instance = NULL;
    if (document == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_scene_asset *asset = sulfur_scene_document_get_scene(document);
    sulfur_scene_instance *created = NULL;
    sulfur_status status = sulfur_scene_instance_create(asset, &created);
    if (status == SULFUR_STATUS_SUCCESS && document->model != NULL &&
        asset->initial_bindings[SULFUR_SCENE_BIND_VIEWPOINT] == 0U) {
        uint32_t camera = model_viewpoint(asset, 0U);
        if (camera == UINT32_MAX) {
            status = sulfur_scene_instance_add_default_viewpoint(created, &camera);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_instance_bind(created, SULFUR_SCENE_BIND_VIEWPOINT, camera, true, 0.);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_update(created);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_scene_instance_destroy(created);
        return status;
    }
    *instance = created;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status prepare_animation(const sulfur_animation_clip *clip, const sulfur_animation_playback *requested,
    sulfur_animation_playback *playback)
{
    *playback = requested != NULL ? *requested : (sulfur_animation_playback){.speed = 1., .loop = true};
    if (!isfinite(playback->time) || !isfinite(playback->speed)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    playback->time = fmax(playback->time, clip->start);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status evaluate_animations(sulfur_scene_document_runtime *runtime, double elapsed)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_source_asset(runtime->instance);
    uint32_t count = 0;
    for (uint32_t i = 0; i < runtime->animation_count; ++i) {
        const struct scene_animation_playback *animation = &runtime->animations[i];
        if (animation->weight == 0.f) {
            continue;
        }
        sulfur_animation_playback playback = animation->playback;
        const sulfur_animation_clip *clip = &asset->clips[i];
        if (elapsed != 0.) {
            const sulfur_status status = sulfur_animation_playback_advance(clip, elapsed, &playback);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
        runtime->layers[count++] = (sulfur_animation_layer){
            .sample = {.clip = clip, .time = playback.time}, .weight = animation->weight,
        };
    }
    if (count == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_status status = runtime->layered ?
        sulfur_animation_apply_layers(runtime->instance, runtime->layers, count) :
        sulfur_animation_apply(runtime->instance, &runtime->layers[0].sample, NULL, 0.f);
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t i = 0; i < count; ++i) {
            const ptrdiff_t index = runtime->layers[i].sample.clip - asset->clips;
            runtime->animations[index].playback.time = runtime->layers[i].sample.time;
        }
    }
    return status;
}

sulfur_status sulfur_scene_document_runtime_create_with_script_permissions(const sulfur_scene_document *document,
    sulfur_scene_instance *instance, const sulfur_scene_document_runtime_configuration *config,
    const sulfur_scene_document_script_permissions *permissions, sulfur_scene_document_runtime **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (document == NULL || instance == NULL ||
        sulfur_scene_instance_get_source_asset(instance) != sulfur_scene_document_get_scene(document)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_scene_document_runtime_configuration defaults;
    if (config == NULL) {
        sulfur_scene_document_runtime_configuration_default(&defaults);
        config = &defaults;
    }
    if (!isfinite(config->start_time)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_scene_document_runtime *runtime = calloc(1, sizeof(*runtime));
    if (runtime == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *runtime = (sulfur_scene_document_runtime){.document = document, .instance = instance,
        .animation_count = sulfur_scene_instance_get_source_asset(instance)->clip_count, .time = config->start_time,
        .start_time = config->start_time, .aspect = 1.f, .evaluation_pending = true};
    if (runtime->animation_count != 0U) {
        runtime->animations = calloc(runtime->animation_count, sizeof(*runtime->animations));
        runtime->layers = calloc(runtime->animation_count, sizeof(*runtime->layers));
        if (runtime->animations == NULL || runtime->layers == NULL) {
            sulfur_scene_document_runtime_destroy(runtime);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (document->x3d != NULL) {
        status = document->x3d_api->runtime_create(document->x3d, instance, &runtime->x3d);
        if (status == SULFUR_STATUS_SUCCESS && config->audio_renderer != NULL) {
            status = sulfur_scene_document_runtime_set_audio(runtime, config->audio_renderer, config->audio_sample_rate);
        }
        if (status == SULFUR_STATUS_SUCCESS && document->retain_scripts && config->script_worker_path != NULL) {
            const sulfur_x3d_script_configuration scripts = {.worker_path = config->script_worker_path,
                .policy = config->script_policy, .request_timeout_ns = config->script_request_timeout_ns,
                .event_loop = config->event_loop, .print = config->print, .print_user = config->print_user};
            status = runtime->document->x3d_api->runtime_enable_scripts_with_permission(runtime->x3d, &scripts,
                permissions != NULL ? permissions->allow_script : NULL, permissions != NULL ? permissions->user : NULL);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && config->animation != SULFUR_SCENE_DOCUMENT_NONE) {
        status = sulfur_scene_document_runtime_play_animation(runtime, config->animation, &config->playback);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_scene_document_runtime_destroy(runtime);
        return status;
    }
    *out = runtime;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_document_runtime_create(const sulfur_scene_document *document,
    sulfur_scene_instance *instance, const sulfur_scene_document_runtime_configuration *config,
    sulfur_scene_document_runtime **out)
{
    return sulfur_scene_document_runtime_create_with_script_permissions(document, instance, config, NULL, out);
}

sulfur_status sulfur_scene_document_runtime_step(sulfur_scene_document_runtime *runtime, double time, float aspect)
{
    if (runtime == NULL || !isfinite(time) || time < runtime->time || !isfinite(aspect) || !(aspect > 0.f)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = evaluate_animations(runtime, time - runtime->time);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    runtime->time = time;
    runtime->aspect = aspect;
    status = runtime->x3d != NULL ? runtime->document->x3d_api->runtime_step(runtime->x3d, time, aspect) :
        sulfur_scene_instance_update_at(runtime->instance, time);
    if (status == SULFUR_STATUS_SUCCESS) {
        runtime->evaluation_pending = false;
    }
    return status;
}

sulfur_status sulfur_scene_document_runtime_evaluate_instance(void *user, sulfur_scene_instance *instance, double time)
{
    sulfur_scene_document_runtime *runtime = user;
    if (runtime == NULL || runtime->instance != instance) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_status status = sulfur_scene_document_runtime_step(runtime, time, runtime->aspect);
    if (status == SULFUR_STATUS_SUCCESS && runtime->x3d != NULL &&
        !runtime->document->x3d_api->runtime_evaluated_at(runtime->x3d, time)) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    return status;
}

sulfur_status sulfur_scene_document_runtime_get_state(const sulfur_scene_document_runtime *runtime,
    double sample_period, sulfur_scene_document_runtime_state *state)
{
    if (runtime == NULL || state == NULL || !isfinite(sample_period) || sample_period <= 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *state = (sulfur_scene_document_runtime_state){.evaluation_deadline = INFINITY, .load_deadline = INFINITY};
    if (runtime->x3d != NULL) {
        runtime->document->x3d_api->runtime_services(runtime->x3d, sample_period, state);
    }
    for (uint32_t i = 0; i < runtime->animation_count; ++i) {
        const struct scene_animation_playback *animation = &runtime->animations[i];
        const sulfur_animation_clip *clip = &sulfur_scene_instance_get_source_asset(runtime->instance)->clips[i];
        const double speed = animation->playback.speed;
        if (animation->weight > 0 && !animation->playback.paused && clip->end > clip->start && speed != 0 &&
            (animation->playback.loop ||
                (speed > 0 ? animation->playback.time < clip->end : animation->playback.time > clip->start))) {
            state->evaluation_deadline = fmin(state->evaluation_deadline, runtime->time + sample_period);
            break;
        }
    }
    if (runtime->evaluation_pending) {
        state->evaluation_deadline = runtime->time;
    }
    for (const sulfur_scene_document_load *load = runtime->loads; load != NULL; load = load->next) {
        if (!load->published && (load->finished || sulfur_scheduler_native_job_poll(load->native_job, NULL))) {
            state->evaluation_deadline = runtime->time;
            break;
        }
    }
    state->evaluation_deadline = fmax(state->evaluation_deadline, runtime->time);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_document_runtime_set_audio(sulfur_scene_document_runtime *runtime,
    sulfur_audio_renderer *renderer, uint32_t sample_rate)
{
    if (runtime == NULL || (renderer != NULL && sample_rate == 0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (runtime->x3d == NULL) {
        return renderer == NULL ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_UNSUPPORTED;
    }
    if (renderer == NULL) {
        return runtime->document->x3d_api->runtime_disable_audio(runtime->x3d);
    }
    const sulfur_x3d_audio_configuration audio = {.renderer = renderer, .sample_rate = sample_rate,
        .time_origin = runtime->start_time};
    return runtime->document->x3d_api->runtime_enable_audio(runtime->x3d, &audio);
}

sulfur_status sulfur_scene_document_runtime_play_animation(sulfur_scene_document_runtime *runtime, uint32_t animation,
    const sulfur_animation_playback *playback)
{
    if (runtime == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct scene_animation_playback next = {.weight = 1.f};
    if (animation != SULFUR_SCENE_DOCUMENT_NONE) {
        if (animation >= runtime->animation_count) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        const sulfur_animation_clip *clip = &sulfur_scene_instance_get_source_asset(runtime->instance)->clips[animation];
        sulfur_status status = prepare_animation(clip, playback, &next.playback);
        if (status == SULFUR_STATUS_SUCCESS) {
            const sulfur_animation_sample sample = {.clip = clip, .time = next.playback.time};
            status = sulfur_animation_apply(runtime->instance, &sample, NULL, 0.f);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    for (uint32_t i = 0; i < runtime->animation_count; ++i) {
        runtime->animations[i] = i == animation ? next : (struct scene_animation_playback){0};
    }
    runtime->layered = false;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_document_runtime_set_animation(sulfur_scene_document_runtime *runtime, uint32_t animation,
    const sulfur_animation_playback *playback, float weight)
{
    if (runtime == NULL || !isfinite(weight) || weight <= 0.f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (animation >= runtime->animation_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const sulfur_animation_clip *clip = &sulfur_scene_instance_get_source_asset(runtime->instance)->clips[animation];
    struct scene_animation_playback next = {.weight = weight};
    sulfur_status status = prepare_animation(clip, playback, &next.playback);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const struct scene_animation_playback previous = runtime->animations[animation];
    const bool layered = runtime->layered;
    runtime->animations[animation] = next;
    runtime->layered = true;
    status = evaluate_animations(runtime, 0.);
    if (status != SULFUR_STATUS_SUCCESS) {
        runtime->animations[animation] = previous;
        runtime->layered = layered;
    }
    return status;
}

sulfur_status sulfur_scene_document_runtime_get_animation(const sulfur_scene_document_runtime *runtime,
    uint32_t animation, sulfur_animation_playback *playback, float *weight)
{
    if (runtime == NULL || playback == NULL || weight == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (animation >= runtime->animation_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *playback = runtime->animations[animation].playback;
    *weight = runtime->animations[animation].weight;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_document_runtime_stop_animation(sulfur_scene_document_runtime *runtime, uint32_t animation)
{
    if (runtime == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (animation >= runtime->animation_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    runtime->animations[animation].weight = 0.f;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_document_runtime_select_viewpoint(sulfur_scene_document_runtime *runtime,
    uint32_t viewpoint, float aspect, double time)
{
    if (runtime == NULL || !(aspect > 0.f) || !isfinite(time)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (runtime->x3d != NULL) {
        return runtime->document->x3d_api->select_viewpoint_at(runtime->document->x3d, runtime->instance, viewpoint, aspect, time);
    }
    const uint32_t occurrence = model_viewpoint(sulfur_scene_instance_get_asset(runtime->instance), viewpoint);
    if (occurrence == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return sulfur_scene_instance_bind_viewpoint(runtime->instance, occurrence, aspect, SULFUR_SCENE_CAMERA_TELEPORT,
        time, 0.);
}

sulfur_status sulfur_scene_document_runtime_pointer(sulfur_scene_document_runtime *runtime, double time,
    sulfur_scene_viewport viewport, sulfur_vec2d position, sulfur_scene_document_pointer_phase phase, bool *captured)
{
    static const sulfur_x3d_pointer_phase phases[] = {
        [SULFUR_SCENE_DOCUMENT_POINTER_MOVE] = SULFUR_X3D_POINTER_MOVE,
        [SULFUR_SCENE_DOCUMENT_POINTER_PRESS] = SULFUR_X3D_POINTER_PRESS,
        [SULFUR_SCENE_DOCUMENT_POINTER_RELEASE] = SULFUR_X3D_POINTER_RELEASE,
        [SULFUR_SCENE_DOCUMENT_POINTER_LEAVE] = SULFUR_X3D_POINTER_LEAVE};
    if (runtime == NULL || captured == NULL || (unsigned)phase > SULFUR_SCENE_DOCUMENT_POINTER_LEAVE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *captured = false;
    return runtime->x3d != NULL ?
        runtime->document->x3d_api->runtime_pointer(runtime->x3d, time, viewport, position, phases[phase], captured) :
        SULFUR_STATUS_SUCCESS;
}

static sulfur_x3d_key_action x3d_key_action(size_t key)
{
    if (key >= KEY_F1 && key <= KEY_F10) {
        return (sulfur_x3d_key_action)(SULFUR_X3D_KEY_F1 + (key - KEY_F1));
    }
    switch (key) {
    case KEY_F11: return (sulfur_x3d_key_action)(SULFUR_X3D_KEY_F1 + 10);
    case KEY_F12: return SULFUR_X3D_KEY_F12;
    case KEY_HOME: return SULFUR_X3D_KEY_HOME;
    case KEY_END: return SULFUR_X3D_KEY_END;
    case KEY_PAGEUP: return SULFUR_X3D_KEY_PAGE_UP;
    case KEY_PAGEDOWN: return SULFUR_X3D_KEY_PAGE_DOWN;
    case KEY_UP: return SULFUR_X3D_KEY_UP;
    case KEY_DOWN: return SULFUR_X3D_KEY_DOWN;
    case KEY_LEFT: return SULFUR_X3D_KEY_LEFT;
    case KEY_RIGHT: return SULFUR_X3D_KEY_RIGHT;
    case KEY_BACKSPACE: return SULFUR_X3D_KEY_BACKSPACE;
    case KEY_ENTER:
    case KEY_KPENTER: return SULFUR_X3D_KEY_ENTER;
    case KEY_ESC: return SULFUR_X3D_KEY_ESCAPE;
    default: return SULFUR_X3D_KEY_CHARACTER;
    }
}

sulfur_status sulfur_scene_document_runtime_key(sulfur_scene_document_runtime *runtime, double time,
    const sulfur_input_event *event, bool *consumed)
{
    if (runtime == NULL || event == NULL || consumed == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *consumed = false;
    return runtime->x3d != NULL ?
        runtime->document->x3d_api->runtime_key_input(runtime->x3d, time, event, x3d_key_action(event->control_index), consumed) :
        SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_document_runtime_cancel_input(sulfur_scene_document_runtime *runtime, double time)
{
    if (runtime == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return runtime->x3d != NULL ? runtime->document->x3d_api->runtime_cancel_input(runtime->x3d, time) : SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_document_runtime_input(sulfur_scene_document_runtime *runtime, double time,
    sulfur_scene_viewport viewport, const sulfur_input_event *event, bool *consumed, bool *capture)
{
    if (runtime == NULL || event == NULL || consumed == NULL || capture == NULL || !isfinite(time)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *consumed = *capture = false;
    sulfur_scene_document_pointer_phase phase;
    switch (event->kind) {
    case SULFUR_INPUT_POINTER_ENTERED:
    case SULFUR_INPUT_POINTER_MOVED:
        phase = SULFUR_SCENE_DOCUMENT_POINTER_MOVE;
        break;
    case SULFUR_INPUT_BUTTON_PRESSED:
        phase = SULFUR_SCENE_DOCUMENT_POINTER_PRESS;
        break;
    case SULFUR_INPUT_BUTTON_RELEASED:
        phase = SULFUR_SCENE_DOCUMENT_POINTER_RELEASE;
        break;
    case SULFUR_INPUT_POINTER_LEFT:
        phase = SULFUR_SCENE_DOCUMENT_POINTER_LEAVE;
        break;
    case SULFUR_INPUT_FOCUS_CHANGED:
        return event->focused ? SULFUR_STATUS_SUCCESS : sulfur_scene_document_runtime_cancel_input(runtime, time);
    case SULFUR_INPUT_EVENTS_LOST:
    case SULFUR_INPUT_DEVICE_DISCONNECTED:
        return sulfur_scene_document_runtime_cancel_input(runtime, time);
    default:
        return sulfur_scene_document_runtime_key(runtime, time, event, consumed);
    }
    const sulfur_status status = sulfur_scene_document_runtime_pointer(runtime, time, viewport,
        (sulfur_vec2d){event->x, event->y}, phase, consumed);
    *capture = *consumed && phase == SULFUR_SCENE_DOCUMENT_POINTER_PRESS;
    return status;
}

sulfur_status sulfur_scene_document_runtime_take_load(sulfur_scene_document_runtime *runtime, double time,
    sulfur_scene_document_load **load)
{
    if (load == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *load = NULL;
    if (runtime == NULL || !isfinite(time)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (runtime->x3d == NULL || runtime->document->x3d_api->runtime_inline_deadline(runtime->x3d) > time) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_scene_document_load *taken = calloc(1, sizeof(*taken));
    if (taken == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    taken->x3d_api = runtime->document->x3d_api;
    taken->config = &runtime->document->x3d_config;
    const sulfur_status status = runtime->document->x3d_api->runtime_take_inline(runtime->x3d, time, &taken->job);
    if (status != SULFUR_STATUS_SUCCESS || taken->job == NULL) {
        free(taken);
        return status == SULFUR_STATUS_RESOURCE_BUSY ? SULFUR_STATUS_SUCCESS : status;
    }
    taken->runtime = runtime;
    taken->next = runtime->loads;
    runtime->loads = taken;
    *load = taken;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status load_inline(void *user)
{
    sulfur_scene_document_load *load = user;
    return load->x3d_api->inline_job_load(load->job, load->config);
}

sulfur_status sulfur_scene_document_load_run(sulfur_scene_document_load *load)
{
    if (load == NULL || load->runtime == NULL || load->native_job != NULL || load->finished || load->published) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_asset_cache *cache = load->runtime->document->asset_cache;
    load->status = cache != NULL ? sulfur_asset_cache_run(cache, load_inline, load) : load_inline(load);
    load->finished = true;
    return load->status;
}

static sulfur_status run_deferred_load(const sulfur_scheduler_native_job *job, void *user)
{
    sulfur_scene_document_load *load = user;
    (void)job;
    sulfur_asset_cache *cache = load->runtime->document->asset_cache;
    return cache != NULL ? sulfur_asset_cache_run(cache, load_inline, load) : load_inline(load);
}

static void notify_deferred_load(void *user, sulfur_scheduler_native_result result)
{
    sulfur_scene_document_load *load = user;
    (void)result;
    load->notify(load->notify_user);
}

sulfur_status sulfur_scene_document_load_submit_notify(sulfur_scene_document_load *load,
    sulfur_scene_document_load_notify_function notify, void *user)
{
    if (load == NULL || load->runtime == NULL || load->finished || load->published || load->native_job != NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    load->notify = notify;
    load->notify_user = user;
    return sulfur_scheduler_submit_native(run_deferred_load, load, notify != NULL ? notify_deferred_load : NULL,
        &load->native_job);
}

sulfur_status sulfur_scene_document_load_submit(sulfur_scene_document_load *load)
{
    return sulfur_scene_document_load_submit_notify(load, NULL, NULL);
}

bool sulfur_scene_document_load_poll(sulfur_scene_document_load *load, sulfur_status *status)
{
    if (load == NULL) {
        return false;
    }
    if (load->native_job != NULL) {
        sulfur_scheduler_native_result result;
        if (!sulfur_scheduler_native_job_poll(load->native_job, &result)) {
            return false;
        }
        if (result.cancelled) {
            load->x3d_api->inline_job_cancel(load->job);
        }
        load->status = result.cancelled ? SULFUR_STATUS_RESOURCE_BUSY : result.status;
        load->finished = true;
    }
    if (load->finished && status != NULL) {
        *status = load->status;
    }
    return load->finished;
}

sulfur_status sulfur_scene_document_load_join(sulfur_scene_document_load *load, sulfur_status *status)
{
    if (load == NULL || (!load->finished && load->native_job == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (load->native_job != NULL) {
        const sulfur_status joined = sulfur_scheduler_native_job_join(load->native_job, NULL);
        if (joined != SULFUR_STATUS_SUCCESS) return joined;
    }
    (void)sulfur_scene_document_load_poll(load, status);
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_scene_document_load_cancel(sulfur_scene_document_load *load)
{
    if (load != NULL) {
        load->x3d_api->inline_job_cancel(load->job);
        sulfur_scheduler_native_job_cancel(load->native_job);
    }
}

sulfur_status sulfur_scene_document_runtime_complete_load(sulfur_scene_document_runtime *runtime,
    sulfur_scene_document_load *load, double time)
{
    if (runtime == NULL || load == NULL || runtime->x3d == NULL || load->runtime != runtime || load->published) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (load->native_job != NULL && !sulfur_scene_document_load_poll(load, NULL)) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    const sulfur_status status = runtime->document->x3d_api->runtime_complete_inline(runtime->x3d, load->job, time);
    load->published = status != SULFUR_STATUS_INVALID_ARGUMENT;
    if (status == SULFUR_STATUS_SUCCESS) {
        runtime->evaluation_pending = true;
    }
    return status;
}

static void finish_load_job(sulfur_scene_document_load *load)
{
    if (load->native_job != NULL) {
        if (!sulfur_scene_document_load_poll(load, NULL)) {
            sulfur_scene_document_load_cancel(load);
        }
        (void)sulfur_scene_document_load_join(load, NULL);
        sulfur_scheduler_native_job_release(load->native_job);
        load->native_job = NULL;
    }
}

void sulfur_scene_document_load_destroy(sulfur_scene_document_load *load)
{
    if (load != NULL) {
        if (load->runtime != NULL) {
            sulfur_scene_document_load **link = &load->runtime->loads;
            while (*link != load) link = &(*link)->next;
            *link = load->next;
        }
        finish_load_job(load);
        load->x3d_api->inline_job_destroy(load->job);
        free(load);
    }
}

size_t sulfur_scene_document_runtime_diagnostic_count(const sulfur_scene_document_runtime *runtime,
    uint64_t *revision)
{
    size_t count = 0, omitted = 0;
    uint64_t current = 0;
    if (runtime != NULL && runtime->x3d != NULL) {
        (void)runtime->document->x3d_api->runtime_diagnostics(runtime->x3d, &count, &omitted, &current);
    }
    if (revision != NULL) {
        *revision = current;
    }
    return count;
}

sulfur_status sulfur_scene_document_runtime_get_diagnostic(const sulfur_scene_document_runtime *runtime,
    size_t index, sulfur_scene_document_diagnostic *diagnostic)
{
    if (runtime == NULL || diagnostic == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t count = 0, omitted = 0;
    uint64_t revision = 0;
    const sulfur_x3d_document_diagnostic *diagnostics = runtime->x3d != NULL ?
        runtime->document->x3d_api->runtime_diagnostics(runtime->x3d, &count, &omitted, &revision) : NULL;
    if (diagnostics == NULL || index >= count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    from_x3d(&diagnostics[index], SULFUR_STATUS_SUCCESS, diagnostic);
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_scene_document_runtime_destroy(sulfur_scene_document_runtime *runtime)
{
    if (runtime != NULL) {
        while (runtime->loads != NULL) {
            sulfur_scene_document_load *load = runtime->loads;
            runtime->loads = load->next;
            finish_load_job(load);
            load->runtime = NULL;
        }
        if (runtime->x3d != NULL) {
            runtime->document->x3d_api->runtime_shutdown_scripts(runtime->x3d);
            runtime->document->x3d_api->runtime_destroy(runtime->x3d);
        }
        free(runtime->layers);
        free(runtime->animations);
        free(runtime);
    }
}

void sulfur_scene_document_destroy(sulfur_scene_document *document)
{
    if (document == NULL || atomic_fetch_sub_explicit(&document->references, 1U, memory_order_acq_rel) != 1U) {
        return;
    }
    sulfur_asset_cache_destroy(document->asset_cache);
    if (document->owner != NULL) {
        sulfur_scene_document_destroy(document->owner);
    } else {
        if (document->x3d != NULL) {
            document->x3d_api->destroy(document->x3d);
        }
        sulfur_model_destroy(document->model);
        free(document->source);
    }
    free(document);
}

const sulfur_x3d *sulfur_scene_document_get_x3d(const sulfur_scene_document *document)
{
    return document != NULL ? document->x3d : NULL;
}

const sulfur_model *sulfur_scene_document_get_model(const sulfur_scene_document *document)
{
    return document != NULL ? document->model : NULL;
}

sulfur_x3d_runtime *sulfur_scene_document_runtime_get_x3d(sulfur_scene_document_runtime *runtime)
{
    return runtime != NULL ? runtime->x3d : NULL;
}

enum { SCENE_DOCUMENT_STATE_VERSION = 1 };

struct scene_document_state_header {
    double time, start_time;
    float aspect;
    uint32_t animation_count;
    uint8_t layered, evaluation_pending, format;
};

sulfur_status sulfur_scene_document_runtime_capture_state(const sulfur_scene_document_runtime *runtime,
    sulfur_scene_state *state)
{
    if (runtime == NULL || state == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    struct scene_document_state_header header;
    memset(&header, 0, sizeof(header));
    header.time = runtime->time;
    header.start_time = runtime->start_time;
    header.aspect = runtime->aspect;
    header.animation_count = runtime->animation_count;
    header.layered = runtime->layered;
    header.evaluation_pending = runtime->evaluation_pending;
    header.format = runtime->x3d != NULL;
    const size_t size = sizeof(header) + (size_t)runtime->animation_count * sizeof(*runtime->animations);
    unsigned char *data = malloc(size);
    if (data == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    memcpy(data, &header, sizeof(header));
    if (runtime->animation_count != 0U) {
        memcpy(data + sizeof(header), runtime->animations, (size_t)runtime->animation_count * sizeof(*runtime->animations));
    }
    sulfur_status status = sulfur_scene_state_set_section(state, SULFUR_SCENE_STATE_TAG('S','D','O','C'),
        SCENE_DOCUMENT_STATE_VERSION, data, size);
    free(data);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_capture_state(runtime->instance, state);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_time_sensors_capture_state(runtime->instance, state);
    if (status == SULFUR_STATUS_SUCCESS && runtime->x3d != NULL) {
        status = runtime->document->x3d_api->runtime_capture_state(runtime->x3d, state);
    }
    for (const sulfur_scene_document_load *load = runtime->loads; load != NULL && status == SULFUR_STATUS_SUCCESS;
         load = load->next) {
        if (!load->published) status = sulfur_scene_state_add_unsupported(state, "Scene document: loads in progress");
    }
    return status;
}

sulfur_status sulfur_scene_document_runtime_restore_state(sulfur_scene_document_runtime *runtime,
    const sulfur_scene_state *state)
{
    const void *data;
    size_t size;
    uint32_t version;
    if (runtime == NULL || state == NULL ||
        sulfur_scene_state_get_section(state, SULFUR_SCENE_STATE_TAG('S','D','O','C'), &version, &data, &size) !=
        SULFUR_STATUS_SUCCESS || size < sizeof(struct scene_document_state_header)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (version != SCENE_DOCUMENT_STATE_VERSION) return SULFUR_STATUS_UNSUPPORTED;
    struct scene_document_state_header header;
    memcpy(&header, data, sizeof(header));
    if (header.animation_count != runtime->animation_count || header.format != (runtime->x3d != NULL) ||
        size != sizeof(header) + (size_t)header.animation_count * sizeof(*runtime->animations) ||
        !isfinite(header.time) || !isfinite(header.aspect) || !(header.aspect > 0.f)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_scene_instance_restore_state(runtime->instance, state);
    if (status == SULFUR_STATUS_SUCCESS && runtime->x3d != NULL) {
        status = runtime->document->x3d_api->runtime_restore_state(runtime->x3d, state);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_time_sensors_restore_state(runtime->instance, state);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    runtime->time = header.time;
    runtime->start_time = header.start_time;
    runtime->aspect = header.aspect;
    runtime->layered = header.layered != 0U;
    runtime->evaluation_pending = header.evaluation_pending != 0U;
    if (runtime->animation_count != 0U) {
        memcpy(runtime->animations, (const unsigned char *)data + sizeof(header),
            (size_t)runtime->animation_count * sizeof(*runtime->animations));
    }
    return SULFUR_STATUS_SUCCESS;
}
