#define _POSIX_C_SOURCE 200809L
#include <sulfur/format/model.h>
#include "asset_io_internal.h"
#include "gltf/dispatch.h"

#include <errno.h>
#include <stdio.h>
#include <strings.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>

struct sulfur_model {
    sulfur_fbx *fbx;
    sulfur_obj *obj;
    sulfur_scene_asset scene;
    sulfur_scene_node node;
    sulfur_scene_mesh mesh;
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
    const sulfur_model_config *config = user;
    sulfur_asset_resource resource = {0};
    const sulfur_status status = config->resolve(path, max_bytes, config->resolve_user, &resource);
    *out = (sulfur_obj_resource){resource.data, resource.size, resource.release, resource.user};
    return status;
}

static sulfur_status load(const void *data, size_t size, const char *name, bool file, sulfur_model_format format,
    const sulfur_model_config *config, sulfur_model_diagnostic *diagnostic, sulfur_model **out)
{
    if (diagnostic != NULL) {
        *diagnostic = (sulfur_model_diagnostic){.format = format};
    }
    if (format == SULFUR_MODEL_GLTF || format == SULFUR_MODEL_GLB) {
        sulfur_gltf_config opts;
        sulfur_gltf_config_default(&opts);
        if (config != NULL) {
            if (config->gltf != NULL) {
                opts = *config->gltf;
            }
            if (config->resolve != NULL && opts.resolve == NULL && opts.resolve_relative == NULL) {
                opts.resolve = config->resolve;
                opts.resolve_user = config->resolve_user;
            }
        }
        opts.format = format == SULFUR_MODEL_GLB ? SULFUR_GLTF_GLB : SULFUR_GLTF_JSON;
        sulfur_gltf_document *document = NULL;
        sulfur_gltf_diagnostic *details = diagnostic != NULL ? &diagnostic->gltf : NULL;
        sulfur_status status = file ? sulfur_gltf_document_load_file(name, &opts, details, &document) :
            sulfur_gltf_document_load_memory(data, size, name, &opts, details, &document);
        if (status == SULFUR_STATUS_SUCCESS) {
            const sulfur_status support = sulfur_gltf_document_validate(document, details);
            if (support == SULFUR_STATUS_SUCCESS && details != NULL) {
                *details = (sulfur_gltf_diagnostic){.kind = SULFUR_GLTF_DIAGNOSTIC_CONVERSION,
                    .index = SULFUR_GLTF_NO_INDEX, .asset = {.status = SULFUR_STATUS_UNSUPPORTED}};
                snprintf(details->asset.reason, sizeof(details->asset.reason), "glTF scene conversion is unavailable");
                snprintf(details->asset.source, sizeof(details->asset.source), "%s", name != NULL ? name : "");
            }
            status = SULFUR_STATUS_UNSUPPORTED;
        }
        sulfur_gltf_document_destroy(document);
        return status;
    }
    if (format != SULFUR_MODEL_OBJ && format != SULFUR_MODEL_FBX) {
        return format == SULFUR_MODEL_AUTO ? SULFUR_STATUS_UNSUPPORTED : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_model *model = calloc(1, sizeof(*model));
    if (model == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_status status;
    if (format == SULFUR_MODEL_FBX) {
        sulfur_fbx_config opts;
        if (config == NULL || config->fbx == NULL) sulfur_fbx_config_default(&opts);
        else opts = *config->fbx;
        if (config != NULL && config->resolve != NULL) {
            opts.resolve = config->resolve;
            opts.resolve_user = config->resolve_user;
        }
        sulfur_fbx_diagnostic *details = diagnostic != NULL ? &diagnostic->fbx : NULL;
        status = file ? sulfur_fbx_load_file(name, &opts, details, &model->fbx) :
            sulfur_fbx_load_memory(data, size, name, &opts, details, &model->fbx);
    } else {
        sulfur_obj_config opts;
        if (config == NULL || config->obj == NULL) sulfur_obj_config_default(&opts);
        else opts = *config->obj;
        if (config != NULL && config->resolve != NULL) {
            opts.resolve = resolve_obj;
            opts.resolve_user = (void *)config;
        }
        sulfur_obj_diagnostic *details = diagnostic != NULL ? &diagnostic->obj : NULL;
        status = file ? sulfur_obj_load_file(name, &opts, details, &model->obj) :
            sulfur_obj_load_memory(data, size, name, &opts, details, &model->obj);
        if (status == SULFUR_STATUS_SUCCESS) {
            model->mesh = (sulfur_scene_mesh){.name = "Mesh", .geometry = *sulfur_obj_get_mesh(model->obj)};
            const sulfur_mat4f identity = sulfur_mat4f_identity();
            model->node = (sulfur_scene_node){.name = "Mesh", .parent = UINT32_MAX, .camera = UINT32_MAX,
                .light = UINT32_MAX, .visible = true, .local = identity, .geometry_to_node = identity,
                .rest = {.rotation = {0,0,0,1}, .scale = {1,1,1}}};
            model->scene = (sulfur_scene_asset){.nodes = &model->node, .node_count = 1,
                .meshes = &model->mesh, .mesh_count = 1};
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) *out = model;
    else sulfur_model_destroy(model);
    return status;
}

sulfur_status sulfur_model_load_file(const char *path, const sulfur_model_config *config,
    sulfur_model_diagnostic *diagnostic, sulfur_model **out)
{
    if (diagnostic != NULL) {
        *diagnostic = (sulfur_model_diagnostic){0};
    }
    if (out == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *out = NULL;
    if (path == NULL || *path == '\0') return SULFUR_STATUS_INVALID_ARGUMENT;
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
            sulfur_gltf_config defaults;
            sulfur_gltf_config_default(&defaults);
            const size_t configured = config != NULL && config->gltf != NULL ? config->gltf->limits.max_source_bytes : 0;
            sulfur_asset_resource bytes;
            sulfur_status status = asset_file_resource(open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK),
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

sulfur_status sulfur_model_load_memory(const void *data, size_t size, const char *name, const sulfur_model_config *config,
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
    return model == NULL ? NULL : model->fbx != NULL ? sulfur_fbx_get_scene(model->fbx) : &model->scene;
}

void sulfur_model_destroy(sulfur_model *model)
{
    if (model != NULL) {
        sulfur_fbx_destroy(model->fbx);
        sulfur_obj_destroy(model->obj);
        free(model);
    }
}
