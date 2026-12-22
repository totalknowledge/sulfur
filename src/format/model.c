#define _POSIX_C_SOURCE 200809L
#include "platform/platform_internal.h"
#ifndef _WIN32
#include <strings.h>
#include <unistd.h>
#endif
#include <sulfur/format/model.h>
#include "asset_io_internal.h"
#include "gltf/dispatch.h"

#include <errno.h>
#include <stdio.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>

struct sulfur_model {
    sulfur_fbx *fbx;
    sulfur_scene *native;
    const sulfur_gltf_scene_sources *gltf_sources;
};

static bool starts_json(const char *bytes, size_t size)
{
    size_t i = 0;
    while (i < size && (bytes[i] == ' ' || bytes[i] == '\t' || bytes[i] == '\r' || bytes[i] == '\n')) {
        ++i;
    }
    return i < size && (bytes[i] == '{' || bytes[i] == '[');
}

static sulfur_model_format identify(const void *data, size_t size, const char *path)
{
    const char *bytes = data;
    static const char binary[] = "Kaydara FBX Binary  \0\x1a";
    if (size >= 4 && memcmp(bytes, "glTF", 4) == 0) {
        return SULFUR_MODEL_GLB;
    }
    if (size >= sizeof(binary) && memcmp(bytes, binary, sizeof(binary)) == 0) {
        return SULFUR_MODEL_FBX;
    }
    const char *suffix = path != NULL ? strrchr(path, '.') : NULL;
    if (suffix != NULL) {
        if (strcasecmp(suffix, ".gltf") == 0) return SULFUR_MODEL_GLTF;
        if (strcasecmp(suffix, ".glb") == 0) return SULFUR_MODEL_GLB;
        if (strcasecmp(suffix, ".fbx") == 0) return SULFUR_MODEL_FBX;
    }
    if (starts_json(bytes, size)) {
        return SULFUR_MODEL_AUTO;
    }
    const char *const fields[] = {"FBXHeaderExtension:", "FBXVersion:", "; FBX "};
    for (size_t i = 0; i < size; ++i) {
        if ((unsigned char)bytes[i] < 32U && bytes[i] != '\n' && bytes[i] != '\r' && bytes[i] != '\t') {
            return SULFUR_MODEL_AUTO;
        }
        for (size_t j = 0; j < sizeof(fields) / sizeof(fields[0]); ++j) {
            const size_t length = strlen(fields[j]);
            if (length <= size - i && memcmp(bytes + i, fields[j], length) == 0) return SULFUR_MODEL_FBX;
        }
    }
    return SULFUR_MODEL_OBJ;
}

static sulfur_status resolve_obj(const char *path, size_t max_bytes, void *user, sulfur_obj_resource *out)
{
    sulfur_asset_resource resource = {0};
    const sulfur_model_configuration *config = user;
    const sulfur_status status = config->resolve(path, max_bytes, config->resolve_user, &resource);
    *out = (sulfur_obj_resource){resource.data, resource.size, resource.release, resource.user};
    return status;
}

static void release_obj(void *resource)
{
    sulfur_obj_destroy(resource);
}

static sulfur_status obj_scene(sulfur_obj *obj, sulfur_scene **out)
{
    sulfur_scene *scene = NULL;
    sulfur_status status = sulfur_scene_create(NULL, &scene);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_own_resource(scene, obj, release_obj);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_scene_destroy(scene);
        sulfur_obj_destroy(obj);
        return status;
    }
    const sulfur_scene_mesh mesh = {.name = "Mesh", .geometry = *sulfur_obj_get_mesh(obj)};
    sulfur_scene_node node = sulfur_scene_node_default();
    node.name = "Mesh";
    status = sulfur_scene_add_mesh(scene, &mesh, &node.mesh);
    uint32_t definition, occurrence;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_add_definition(scene, &node, &definition);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instantiate(scene, definition, UINT32_MAX, &occurrence);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        (void)sulfur_scene_get_asset(scene);
        *out = scene;
    } else {
        sulfur_scene_destroy(scene);
    }
    return status;
}

static sulfur_status load(const void *data, size_t size, const char *name, bool file, sulfur_model_format format,
    const sulfur_model_configuration *config, sulfur_model_diagnostic *diagnostic, sulfur_model **out)
{
    if (diagnostic != NULL) {
        *diagnostic = (sulfur_model_diagnostic){.format = format};
    }
    if (format == SULFUR_MODEL_GLTF || format == SULFUR_MODEL_GLB) {
        sulfur_gltf_configuration opts;
        sulfur_gltf_configuration_default(&opts);
        if (config != NULL) {
            if (config->gltf != NULL) {
                opts = *config->gltf;
            }
            if (opts.resolve == NULL && opts.resolve_relative == NULL) {
                opts.resolve = config->resolve;
                opts.resolve_relative = config->resolve_relative;
                opts.resolve_user = config->resolve_user;
            }
        }
        opts.format = format == SULFUR_MODEL_GLB ? SULFUR_GLTF_GLB : SULFUR_GLTF_JSON;
        sulfur_gltf_document *document = NULL;
        sulfur_gltf_diagnostic *details = diagnostic != NULL ? &diagnostic->gltf : NULL;
        sulfur_status status = file ? sulfur_gltf_document_load_file(name, &opts, details, &document) :
            sulfur_gltf_document_load_memory(data, size, name, &opts, details, &document);
        sulfur_scene *scene = NULL;
        const sulfur_gltf_scene_sources *sources = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            const size_t selected = config != NULL && config->gltf_scene_selection != 0 ?
                config->gltf_scene_selection - 1 : SULFUR_GLTF_NO_INDEX;
            status = gltf_build_model_scene(document, selected, details, &scene, &sources);
        }
        sulfur_gltf_document_destroy(document);
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_model *model = calloc(1, sizeof(*model));
            if (model == NULL) {
                sulfur_scene_destroy(scene);
                if (details != NULL) {
                    details->kind = SULFUR_GLTF_DIAGNOSTIC_CONVERSION;
                    asset_diagnostic(&details->asset, SULFUR_ASSET_ALLOCATION_FAILED,
                        SULFUR_STATUS_ALLOCATION_FAILED, "Cannot allocate common model");
                }
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            model->native = scene;
            model->gltf_sources = sources;
            *out = model;
        }
        return status;
    }
    if (format != SULFUR_MODEL_OBJ && format != SULFUR_MODEL_FBX) {
        return format == SULFUR_MODEL_AUTO ? SULFUR_STATUS_UNSUPPORTED : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_model *model = calloc(1, sizeof(*model));
    if (model == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_status status;
    const bool has_provider = config != NULL && (config->resolve != NULL || config->resolve_relative != NULL);
    if (format == SULFUR_MODEL_FBX) {
        sulfur_fbx_configuration opts;
        if (config == NULL || config->fbx == NULL) sulfur_fbx_configuration_default(&opts);
        else opts = *config->fbx;
        if (has_provider) {
            opts.resolve = config->resolve;
            opts.resolve_relative = config->resolve_relative;
            opts.resolve_user = config->resolve_user;
        }
        sulfur_fbx_diagnostic *details = diagnostic != NULL ? &diagnostic->fbx : NULL;
        status = file ? sulfur_fbx_load_file(name, &opts, details, &model->fbx) :
            sulfur_fbx_load_memory(data, size, name, &opts, details, &model->fbx);
    } else {
        sulfur_obj_configuration opts;
        if (config == NULL || config->obj == NULL) sulfur_obj_configuration_default(&opts);
        else opts = *config->obj;
        if (has_provider) {
            opts.resolve = config->resolve != NULL && config->resolve_relative == NULL ? resolve_obj : NULL;
            opts.resolve_relative = config->resolve_relative;
            opts.resolve_user = opts.resolve != NULL ? (void *)config : config->resolve_user;
        }
        sulfur_obj_diagnostic *details = diagnostic != NULL ? &diagnostic->obj : NULL;
        sulfur_obj *obj = NULL;
        status = file ? sulfur_obj_load_file(name, &opts, details, &obj) :
            sulfur_obj_load_memory(data, size, name, &opts, details, &obj);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = obj_scene(obj, &model->native);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) *out = model;
    else sulfur_model_destroy(model);
    return status;
}

sulfur_status sulfur_model_load_file(const char *path, const sulfur_model_configuration *config,
    sulfur_model_diagnostic *diagnostic, sulfur_model **out)
{
    if (diagnostic != NULL) {
        *diagnostic = (sulfur_model_diagnostic){0};
    }
    if (out == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *out = NULL;
    if (path == NULL || *path == '\0') return SULFUR_STATUS_INVALID_ARGUMENT;
    if (asset_location_is_uri(path)) {
        return sulfur_model_load(path, config, diagnostic, out);
    }
    sulfur_model_format format = config != NULL ? config->format : SULFUR_MODEL_AUTO;
    if (format == SULFUR_MODEL_AUTO) {
        const int fd = open(path,O_RDONLY | O_CLOEXEC | O_NONBLOCK);
        if (fd < 0) return SULFUR_STATUS_TRANSFER_FAILED;
        struct stat info;
        char prefix[4096];
        ssize_t count = -1;
        if (fstat(fd,&info) == 0 && S_ISREG(info.st_mode)) {
            do {
                count = read(fd,prefix,sizeof(prefix));
            } while (count < 0 && errno == EINTR);
        }
        close(fd);
        if (count <= 0) return SULFUR_STATUS_TRANSFER_FAILED;
        format = identify(prefix,(size_t)count,path);
        if (format == SULFUR_MODEL_AUTO && starts_json(prefix, (size_t)count)) {
            sulfur_gltf_configuration defaults;
            sulfur_gltf_configuration_default(&defaults);
            const size_t configured = config != NULL && config->gltf != NULL ? config->gltf->limits.max_source_bytes : 0;
            sulfur_asset_resource bytes;
            sulfur_status status = asset_file_resource_cached(open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK), path,
                configured != 0 ? configured : defaults.limits.max_source_bytes, false, NULL, &bytes, NULL);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            status = gltf_identify_json(bytes.data, bytes.size);
            sulfur_asset_resource_release(&bytes);
            if (status == SULFUR_STATUS_SUCCESS) {
                format = SULFUR_MODEL_GLTF;
            }
        }
    }
    return load(NULL, 0U, path, true, format, config, diagnostic, out);
}

sulfur_status sulfur_model_load(const char *location, const sulfur_model_configuration *config,
    sulfur_model_diagnostic *diagnostic, sulfur_model **out)
{
    if (!asset_location_is_uri(location)) {
        asset_load_scope scope = {.network_references = true};
        const bool owner = asset_scope_begin(&scope);
        const sulfur_status status = sulfur_model_load_file(location, config, diagnostic, out);
        asset_scope_end(&scope, owner);
        return status;
    }
    if (diagnostic != NULL) {
        *diagnostic = (sulfur_model_diagnostic){0};
    }
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (strncasecmp(location, "file:", 5) == 0) {
        char *path;
        sulfur_status status = asset_file_uri_path(location, &path);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_model_load(path, config, diagnostic, out);
        }
        free(path);
        return status;
    }
    size_t limit = 128U << 20;
    if (config != NULL) {
        switch (config->format) {
        case SULFUR_MODEL_OBJ:
            limit = config->obj != NULL ? config->obj->max_source_bytes : 64U << 20;
            break;
        case SULFUR_MODEL_FBX:
            if (config->fbx != NULL) {
                limit = config->fbx->max_source_bytes;
            }
            break;
        case SULFUR_MODEL_GLB:
        case SULFUR_MODEL_GLTF:
            if (config->gltf != NULL && config->gltf->limits.max_source_bytes != 0) {
                limit = config->gltf->limits.max_source_bytes;
            }
            break;
        case SULFUR_MODEL_AUTO:
            break;
        }
    }
    asset_load_scope scope = {0};
    const bool owner = asset_scope_begin(&scope);
    sulfur_asset_resource resource;
    sulfur_asset_location identity;
    sulfur_status status = asset_load_location(location, limit, NULL, &resource, &identity);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_model_load_memory(resource.data, resource.size, identity.effective, config, diagnostic, out);
    }
    sulfur_asset_resource_release(&resource);
    asset_scope_end(&scope, owner);
    return status;
}

sulfur_status sulfur_model_load_memory(const void *data, size_t size, const char *name, const sulfur_model_configuration *config,
    sulfur_model_diagnostic *diagnostic, sulfur_model **out)
{
    if (diagnostic != NULL) {
        *diagnostic = (sulfur_model_diagnostic){0};
    }
    if (out == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *out = NULL;
    if (data == NULL || size == 0U) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_model_format format = config != NULL ? config->format : SULFUR_MODEL_AUTO;
    if (format == SULFUR_MODEL_AUTO) {
        format = identify(data, size < 4096U ? size : 4096U, name);
        if (format == SULFUR_MODEL_AUTO && starts_json(data, size) &&
            gltf_identify_json(data, size) == SULFUR_STATUS_SUCCESS) {
            format = SULFUR_MODEL_GLTF;
        }
    }
    return load(data, size, name, false, format, config, diagnostic, out);
}

const sulfur_scene_asset *sulfur_model_get_scene(const sulfur_model *model)
{
    if (model == NULL) {
        return NULL;
    }
    if (model->native != NULL) {
        return sulfur_scene_get_asset(model->native);
    }
    return sulfur_fbx_get_scene(model->fbx);
}

const sulfur_gltf_scene_sources *sulfur_model_get_gltf_sources(const sulfur_model *model)
{
    return model != NULL ? model->gltf_sources : NULL;
}

void sulfur_model_destroy(sulfur_model *model)
{
    if (model != NULL) {
        sulfur_scene_destroy(model->native);
        sulfur_fbx_destroy(model->fbx);
        free(model);
    }
}
