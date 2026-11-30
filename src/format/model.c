#define _POSIX_C_SOURCE 200809L
#include <sulfur/format/model.h>

#include <errno.h>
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

static sulfur_model_format identify(const void *data, size_t size, const char *path)
{
    const char *bytes = data;
    static const char binary[] = "Kaydara FBX Binary  \0\x1a";
    if (size >= sizeof(binary) && memcmp(bytes, binary, sizeof(binary)) == 0) return SULFUR_MODEL_FBX;
    const char *const fields[] = {"FBXHeaderExtension:", "FBXVersion:", "; FBX "};
    for (size_t i = 0U; i < size; ++i) {
        for (size_t j = 0U; j < sizeof(fields) / sizeof(fields[0]); ++j) {
            const size_t length = strlen(fields[j]);
            if (length <= size - i && memcmp(bytes + i, fields[j], length) == 0) return SULFUR_MODEL_FBX;
        }
    }
    const char *suffix = path != NULL ? strrchr(path, '.') : NULL;
    if (suffix != NULL && (strcmp(suffix, ".fbx") == 0 || strcmp(suffix, ".FBX") == 0)) return SULFUR_MODEL_FBX;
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
    if (format != SULFUR_MODEL_OBJ && format != SULFUR_MODEL_FBX) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (diagnostic != NULL) *diagnostic = (sulfur_model_diagnostic){.format = format};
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
    }
    return load(NULL, 0U, path, true, format, config, diagnostic, out);
}

sulfur_status sulfur_model_load_memory(const void *data, size_t size, const char *name, const sulfur_model_config *config,
    sulfur_model_diagnostic *diagnostic, sulfur_model **out)
{
    if (out == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *out = NULL;
    if (data == NULL || size == 0U) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_model_format format = config != NULL ? config->format : SULFUR_MODEL_AUTO;
    if (format == SULFUR_MODEL_AUTO) format = identify(data, size < 4096U ? size : 4096U, name);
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
