#define _XOPEN_SOURCE 700
#include "platform/platform_internal.h"
#ifndef _WIN32
#include <strings.h>
#include <unistd.h>
#endif
#include "fbx_internal.h"
#include "../asset_io_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

double fbx_time(void)
{
    struct timespec now;
    return sulfur_monotonic_time(&now) == 0 ? (double)now.tv_sec + (double)now.tv_nsec * 1e-9 : 0.;
}

sulfur_status fbx_fail(fbx_import *import, sulfur_status status, sulfur_fbx_diagnostic_kind kind, const char *reason)
{
    if (import->status == SULFUR_STATUS_SUCCESS) {
        import->status = status;
        if (import->diagnostic != NULL) {
            import->diagnostic->kind = kind;
            snprintf(import->diagnostic->reason, sizeof(import->diagnostic->reason), "%s", reason);
        }
    }
    return import->status;
}

void fbx_warn(fbx_import *import, sulfur_fbx_diagnostic_kind kind, const char *reason)
{
    if (import->diagnostic != NULL) {
        if (import->diagnostic->warning_count != UINT32_MAX) {
            ++import->diagnostic->warning_count;
        }
        if (import->diagnostic->kind == SULFUR_FBX_DIAGNOSTIC_NONE) {
            import->diagnostic->kind = kind;
            snprintf(import->diagnostic->reason, sizeof(import->diagnostic->reason), "%s", reason);
        }
    }
}

void *fbx_alloc(fbx_import *import, size_t count, size_t size)
{
    if (count == 0U || import->status != SULFUR_STATUS_SUCCESS) {
        return NULL;
    }
    const size_t remaining = import->config.max_retained_bytes - import->asset->bytes;
    if (remaining < sizeof(fbx_allocation) || count > (remaining - sizeof(fbx_allocation)) / size) {
        fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "retained asset memory limit exceeded");
        return NULL;
    }
    const size_t bytes = sizeof(fbx_allocation) + count * size;
    fbx_allocation *block = calloc(1, bytes);
    if (block == NULL) {
        fbx_fail(import, SULFUR_STATUS_ALLOCATION_FAILED, SULFUR_FBX_DIAGNOSTIC_LIMIT, "cannot allocate asset data");
        return NULL;
    }
    block->next = import->asset->allocations;
    import->asset->allocations = block;
    import->asset->bytes += bytes;
    return block + 1;
}

char *fbx_string(fbx_import *import, ufbx_string text)
{
    char *value = fbx_alloc(import, text.length + 1, 1);
    if (value != NULL && text.length != 0U) {
        memcpy(value, text.data, text.length);
    }
    return value;
}

sulfur_vec3f fbx_vec3(ufbx_vec3 v) { return (sulfur_vec3f){(float)v.x, (float)v.y, (float)v.z}; }
sulfur_vec2f fbx_vec2(ufbx_vec2 v) { return (sulfur_vec2f){(float)v.x, (float)v.y}; }
sulfur_quatf fbx_quat(ufbx_quat q) { return (sulfur_quatf){(float)q.x, (float)q.y, (float)q.z, (float)q.w}; }

sulfur_mat4f fbx_matrix(ufbx_matrix m)
{
    return (sulfur_mat4f){{(float)m.m00, (float)m.m01, (float)m.m02, (float)m.m03,
        (float)m.m10, (float)m.m11, (float)m.m12, (float)m.m13,
        (float)m.m20, (float)m.m21, (float)m.m22, (float)m.m23, 0.f, 0.f, 0.f, 1.f}};
}

bool fbx_finite3(sulfur_vec3f v)
{
    return isfinite(v.x) && isfinite(v.y) && isfinite(v.z);
}

bool fbx_finite_matrix(sulfur_mat4f matrix)
{
    for (unsigned i = 0; i < 16; ++i) {
        if (!isfinite(matrix.m[i])) {
            return false;
        }
    }
    return true;
}

sulfur_status fbx_ufbx_error(fbx_import *import, const ufbx_error *error, sulfur_fbx_diagnostic_kind kind)
{
    switch (error->type) {
    case UFBX_ERROR_MEMORY_LIMIT:
    case UFBX_ERROR_ALLOCATION_LIMIT:
    case UFBX_ERROR_NODE_DEPTH_LIMIT:
    case UFBX_ERROR_CANCELLED:
        return fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, error->description.data);
    case UFBX_ERROR_OUT_OF_MEMORY:
        return fbx_fail(import, SULFUR_STATUS_ALLOCATION_FAILED, kind, error->description.data);
    default:
        return fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, kind, error->description.data);
    }
}

void sulfur_fbx_configuration_default(sulfur_fbx_configuration *config)
{
    if (config != NULL) {
        *config = (sulfur_fbx_configuration){
            .max_source_bytes = 128U << 20U, .max_parser_bytes = 256U << 20U, .max_retained_bytes = 512U << 20U,
            .max_external_bytes = 128U << 20U, .max_embedded_bytes = 128U << 20U, .max_decoded_bytes = 256U << 20U,
            .max_parser_allocations = 1000000U, .max_bake_samples = 4000000U, .max_nodes = 32768U, .max_depth = 128U,
            .max_meshes = 4096U, .max_vertices = 4000000U, .max_indices = 12000000U, .max_polygon_vertices = 1024U,
            .max_materials = 4096U, .max_textures = 4096U, .max_image_dimension = 8192U, .max_external_resources = 4096U,
            .max_joints = 4096U, .max_influences = 4U, .max_clips = 256U, .max_tracks = 100000U,
            .max_keyframes = 4000000U, .max_morph_targets = 4096U, .bake_rate = 30.0,
            .load_geometry = true, .load_materials = true, .load_textures = true, .load_animation = true,
            .load_skeletons = true, .load_cameras = true, .load_lights = true, .load_morphs = true,
        };
    }
}

const sulfur_scene_asset *sulfur_fbx_get_scene(const sulfur_fbx *fbx)
{
    return fbx == NULL ? NULL : &fbx->scene;
}

void sulfur_fbx_destroy(sulfur_fbx *fbx)
{
    if (fbx == NULL) {
        return;
    }
    for (uint32_t i = 0; i < fbx->image_count; ++i) {
        sulfur_image_destroy((sulfur_image *)fbx->images[i].image);
    }
    for (uint32_t i = 0; i < fbx->scene.mesh_count; ++i) {
        sulfur_mesh_destroy(fbx->meshes[i]);
    }
    fbx_allocation *allocation = fbx->allocations;
    while (allocation != NULL) {
        fbx_allocation *next = allocation->next;
        free(allocation);
        allocation = next;
    }
    free(fbx);
}

static void fbx_cameras_lights(fbx_import *import, sulfur_scene_asset *scene)
{
    const size_t cameras = import->config.load_cameras ? import->source->cameras.count : 0U;
    const size_t lights = import->config.load_lights ? import->source->lights.count : 0U;
    if (cameras > import->config.max_nodes || lights > import->config.max_nodes) {
        fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "camera or light count limit exceeded");
        return;
    }
    sulfur_scene_camera *camera_data = fbx_alloc(import, cameras, sizeof(*camera_data));
    sulfur_scene_light *light_data = fbx_alloc(import, lights, sizeof(*light_data));
    scene->cameras = camera_data;
    scene->camera_count = (uint32_t)cameras;
    scene->lights = light_data;
    scene->light_count = (uint32_t)lights;
    const float radians = .017453292519943295f;
    for (size_t i = 0U; i < cameras && import->status == SULFUR_STATUS_SUCCESS; ++i) {
        const ufbx_camera *source = import->source->cameras.data[i];
        const bool ortho = source->projection_mode == UFBX_PROJECTION_MODE_ORTHOGRAPHIC;
        sulfur_scene_camera value = {.name = fbx_string(import, source->name), .orthographic = ortho,
            .vertical_fov = ortho ? 0.f : radians * (float)source->field_of_view_deg.y,
            .aspect = (float)source->aspect_ratio, .near_plane = (float)source->near_plane,
            .far_plane = (float)source->far_plane, .orthographic_size = fbx_vec2(source->orthographic_size),
            .forward = {0,0,-1}, .up = {0,1,0}};
        if (!isfinite(value.near_plane) || !isfinite(value.far_plane) || !isfinite(value.aspect) ||
            !(value.far_plane > value.near_plane) || value.aspect <= 0.f ||
            (!ortho && (!isfinite(value.vertical_fov) || value.vertical_fov <= 0.f)) ||
            (ortho && (!isfinite(value.orthographic_size.x) || !isfinite(value.orthographic_size.y)))) {
            fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_GEOMETRY, "invalid camera properties");
            return;
        }
        camera_data[i] = value;
    }
    for (size_t i = 0U; i < lights && import->status == SULFUR_STATUS_SUCCESS; ++i) {
        const ufbx_light *source = import->source->lights.data[i];
        const double range = ufbx_find_real(&source->props,"EnableFarAttenuation",0.) != 0. ?
            ufbx_find_real(&source->props,"FarAttenuationEnd",0.) : 0.;
        const double source_units = import->source->settings.original_unit_meters;
        const double unit_scale = scene->unit_meters > 0. && source_units > 0. ? source_units / scene->unit_meters : 1.;
        sulfur_scene_light value = {.name = fbx_string(import, source->name),
            .type = source->type == UFBX_LIGHT_POINT ? SULFUR_SCENE_LIGHT_POINT :
                source->type == UFBX_LIGHT_DIRECTIONAL ? SULFUR_SCENE_LIGHT_DIRECTIONAL :
                source->type == UFBX_LIGHT_SPOT ? SULFUR_SCENE_LIGHT_SPOT : SULFUR_SCENE_LIGHT_UNSUPPORTED,
            .color = fbx_vec3(source->color), .direction = fbx_vec3(source->local_direction),
            .intensity = (float)source->intensity, .inner_cone = radians * .5f * (float)source->inner_angle,
            .outer_cone = radians * .5f * (float)source->outer_angle, .decay = (unsigned)source->decay,
            .range = (float)(unit_scale * range), .enabled = source->cast_light,
            .attenuation_unit_meters = source_units > 0. ? source_units : 0.,
            .minimum_distance = (float)(unit_scale * ufbx_find_real(&source->props, "DecayStart", 0.)),
            .shadow = {.requested = source->cast_shadows, .intensity = 1.f}};
        switch (source->decay) {
        case UFBX_LIGHT_DECAY_NONE: value.profile.attenuation = SULFUR_LIGHT_CONSTANT; break;
        case UFBX_LIGHT_DECAY_LINEAR: value.profile.attenuation = SULFUR_LIGHT_INVERSE_LINEAR; break;
        case UFBX_LIGHT_DECAY_QUADRATIC: value.profile.attenuation = SULFUR_LIGHT_INVERSE_SQUARE; break;
        case UFBX_LIGHT_DECAY_CUBIC: value.profile.attenuation = SULFUR_LIGHT_INVERSE_CUBIC; break;
        default:
            value.type = SULFUR_SCENE_LIGHT_UNSUPPORTED;
            fbx_warn(import, SULFUR_FBX_DIAGNOSTIC_UNSUPPORTED, "unrecognized FBX light decay");
            break;
        }
        if (source->type == UFBX_LIGHT_AREA) {
            value.area_shape = source->area_shape == UFBX_LIGHT_AREA_SHAPE_SPHERE ?
                SULFUR_LIGHT_AREA_SPHERE : SULFUR_LIGHT_AREA_RECTANGLE;
        }
        if (!fbx_finite3(value.color) || !fbx_finite3(value.direction) || !isfinite(value.intensity) ||
            !isfinite(value.inner_cone) || !isfinite(value.outer_cone) || !isfinite(value.range) || value.range < 0.f) {
            fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_GEOMETRY, "nonfinite light properties");
            return;
        }
        if (value.type == SULFUR_SCENE_LIGHT_UNSUPPORTED) {
            fbx_warn(import, SULFUR_FBX_DIAGNOSTIC_UNSUPPORTED, source->type == UFBX_LIGHT_AREA ?
                "FBX area shape retained but ufbx does not supply reliable emitter dimensions" :
                "imported light type needs application-specific handling");
        } else if (sulfur_scene_light_validate(&value) != SULFUR_STATUS_SUCCESS) {
            fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_GEOMETRY, "invalid common light properties");
            return;
        }
        if ((source->type == UFBX_LIGHT_POINT || source->type == UFBX_LIGHT_SPOT) &&
            (ufbx_find_real(&source->props, "EnableNearAttenuation", 0.) != 0. ||
            (range > 0. && ufbx_find_real(&source->props, "FarAttenuationStart", range) != range))) {
            fbx_warn(import, SULFUR_FBX_DIAGNOSTIC_UNSUPPORTED, "FBX attenuation ramps are reported as a hard far cutoff");
        }
        light_data[i] = value;
    }
}

static sulfur_scene_axis fbx_scene_axis(ufbx_coordinate_axis axis)
{
    switch (axis) {
    case UFBX_COORDINATE_AXIS_POSITIVE_X: return SULFUR_SCENE_AXIS_POSITIVE_X;
    case UFBX_COORDINATE_AXIS_NEGATIVE_X: return SULFUR_SCENE_AXIS_NEGATIVE_X;
    case UFBX_COORDINATE_AXIS_POSITIVE_Y: return SULFUR_SCENE_AXIS_POSITIVE_Y;
    case UFBX_COORDINATE_AXIS_NEGATIVE_Y: return SULFUR_SCENE_AXIS_NEGATIVE_Y;
    case UFBX_COORDINATE_AXIS_POSITIVE_Z: return SULFUR_SCENE_AXIS_POSITIVE_Z;
    case UFBX_COORDINATE_AXIS_NEGATIVE_Z: return SULFUR_SCENE_AXIS_NEGATIVE_Z;
    default: return SULFUR_SCENE_AXIS_UNKNOWN;
    }
}

static sulfur_status fbx_convert(fbx_import *import)
{
    const ufbx_scene *source = import->source;
    sulfur_scene_asset *scene = &import->asset->scene;
    const sulfur_fbx_configuration *config = &import->config;
    if (source->nodes.count > config->max_nodes || source->meshes.count > config->max_meshes ||
        (config->load_materials && source->materials.count > config->max_materials) ||
        (config->load_textures && source->textures.count > config->max_textures) ||
        (config->load_animation && source->anim_stacks.count > config->max_clips) ||
        (config->load_skeletons && source->bones.count > config->max_joints)) {
        return fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "scene element count limit exceeded");
    }
    const size_t mesh_count = config->load_geometry ? source->meshes.count : 0U;
    sulfur_scene_node *nodes = fbx_alloc(import, source->nodes.count, sizeof(*nodes));
    sulfur_scene_mesh *meshes = fbx_alloc(import, mesh_count, sizeof(*meshes));
    import->asset->meshes = fbx_alloc(import, mesh_count, sizeof(*import->asset->meshes));
    if (import->status != SULFUR_STATUS_SUCCESS) {
        return import->status;
    }
    scene->nodes = nodes;
    scene->node_count = (uint32_t)source->nodes.count;
    scene->meshes = meshes;
    scene->mesh_count = (uint32_t)mesh_count;
    scene->unit_meters = config->target_unit_meters > 0.0 ? config->target_unit_meters : source->settings.unit_meters;
    const ufbx_coordinate_axes axes = source->settings.axes;
    scene->axes = (sulfur_scene_axes){fbx_scene_axis(axes.right),fbx_scene_axis(axes.up),fbx_scene_axis(axes.front)};
    if (config->target_axes.right != SULFUR_FBX_AXIS_SOURCE) {
        scene->axes = (sulfur_scene_axes){(sulfur_scene_axis)config->target_axes.right,
            (sulfur_scene_axis)config->target_axes.up,(sulfur_scene_axis)config->target_axes.front};
    }
    fbx_cameras_lights(import, scene);
    const sulfur_mesh_material *materials = NULL;
    const sulfur_mesh_image *images = NULL;
    if (mesh_count != 0U && config->load_materials) {
        fbx_convert_materials(import, &materials, &images);
    }
    scene->materials = materials;
    scene->material_count = materials != NULL ? (uint32_t)source->materials.count : 0U;
    scene->material_images = images;
    scene->material_image_count = images != NULL ? import->asset->image_count : 0U;
    for (size_t i = 0U; i < mesh_count && import->status == SULFUR_STATUS_SUCCESS; ++i) {
        meshes[i].geometry.materials = materials;
        meshes[i].geometry.material_count = scene->material_count;
        meshes[i].geometry.images = images;
        meshes[i].geometry.image_count = scene->material_image_count;
        const double start = config->profile != NULL ? fbx_time() : 0.;
        const sulfur_status mesh_status = fbx_convert_mesh(import, source->meshes.data[i], &meshes[i]);
        if (config->profile != NULL) config->profile->geometry_seconds += fbx_time() - start;
        if (mesh_status == SULFUR_STATUS_SUCCESS) {
            fbx_convert_deformers(import, source->meshes.data[i], &meshes[i]);
        }
    }
    for (size_t i = 0U; i < source->nodes.count && import->status == SULFUR_STATUS_SUCCESS; ++i) {
        const ufbx_node *node = source->nodes.data[i];
        sulfur_scene_node *target = &nodes[i];
        if (node->typed_id != i || (node->parent != NULL && node->parent->typed_id >= i)) {
            return fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_GEOMETRY, "invalid node hierarchy");
        }
        *target = (sulfur_scene_node){
            .name = fbx_string(import, node->name), .id = node->element_id,
            .parent = node->parent != NULL ? node->parent->typed_id : UINT32_MAX,
            .mesh = node->mesh != NULL && config->load_geometry ? node->mesh->typed_id : UINT32_MAX,
            .camera = node->camera != NULL && scene->cameras != NULL ? node->camera->typed_id : UINT32_MAX,
            .light = node->light != NULL && scene->lights != NULL ? node->light->typed_id : UINT32_MAX,
            .joint = config->load_skeletons && node->bone != NULL, .visible = node->visible,
            .rest = {fbx_vec3(node->local_transform.translation), fbx_quat(node->local_transform.rotation),
                fbx_vec3(node->local_transform.scale)},
            .local = fbx_matrix(node->node_to_parent), .geometry_to_node = fbx_matrix(node->geometry_to_node),
        };
        if (!fbx_finite_matrix(target->local) || !fbx_finite_matrix(target->geometry_to_node)) {
            return fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_GEOMETRY, "nonfinite node transformation");
        }
        if (target->mesh != UINT32_MAX && materials != NULL) {
            uint32_t *slots = fbx_alloc(import, node->materials.count, sizeof(*slots));
            if (slots != NULL) {
                for (size_t j = 0U; j < node->materials.count; ++j) {
                    slots[j] = node->materials.data[j] != NULL ? node->materials.data[j]->typed_id : UINT32_MAX;
                }
                target->materials = slots;
                target->material_count = (uint32_t)node->materials.count;
            }
        }
    }
    if (import->status == SULFUR_STATUS_SUCCESS && config->load_animation) {
        return fbx_convert_animation(import);
    }
    return import->status;
}

static bool fbx_axes(sulfur_fbx_axes user, ufbx_coordinate_axes *axes)
{
    const ufbx_coordinate_axis values[] = {UFBX_COORDINATE_AXIS_UNKNOWN,
        UFBX_COORDINATE_AXIS_POSITIVE_X, UFBX_COORDINATE_AXIS_NEGATIVE_X, UFBX_COORDINATE_AXIS_POSITIVE_Y,
        UFBX_COORDINATE_AXIS_NEGATIVE_Y, UFBX_COORDINATE_AXIS_POSITIVE_Z, UFBX_COORDINATE_AXIS_NEGATIVE_Z};
    if (user.right == 0 && user.up == 0 && user.front == 0) {
        return true;
    }
    if ((unsigned)user.right >= sizeof(values) / sizeof(values[0]) ||
        (unsigned)user.up >= sizeof(values) / sizeof(values[0]) || (unsigned)user.front >= sizeof(values) / sizeof(values[0])) {
        return false;
    }
    *axes = (ufbx_coordinate_axes){values[user.right], values[user.up], values[user.front]};
    return ufbx_coordinate_axes_valid(*axes);
}

static sulfur_status fbx_load(fbx_import *import, const void *data, size_t size, sulfur_fbx **out)
{
    const sulfur_fbx_configuration *config = &import->config;
    if (data == NULL || size == 0U || !isfinite(config->target_unit_meters) || config->target_unit_meters < 0.0 ||
        !isfinite(config->bake_rate) || config->bake_rate <= 0.0 || config->max_parser_bytes < 2U || config->max_depth == 0U || config->max_parser_allocations == 0U) {
        return fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_PARSER, "invalid FBX input or configuration");
    }
    if (size > config->max_source_bytes || config->max_retained_bytes < sizeof(sulfur_fbx)) {
        return fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "source or retained size limit exceeded");
    }
    ufbx_load_opts options = {
        .temp_allocator = {.memory_limit = config->max_parser_bytes / 2U, .allocation_limit = config->max_parser_allocations},
        .result_allocator = {.memory_limit = config->max_parser_bytes / 2U, .allocation_limit = config->max_parser_allocations},
        .ignore_geometry = !config->load_geometry, .ignore_animation = !config->load_animation,
        .ignore_embedded = !config->load_geometry || !config->load_textures || !config->load_materials,
        .skip_skin_vertices = !config->load_skeletons || !config->load_geometry, .use_blender_pbr_material = true,
        .retain_dom = config->load_skeletons && config->load_geometry,
        .load_external_files = false, .index_error_handling = UFBX_INDEX_ERROR_HANDLING_ABORT_LOADING,
        .node_depth_limit = config->max_depth, .file_format = UFBX_FILE_FORMAT_FBX,
        .inherit_mode_handling = UFBX_INHERIT_MODE_HANDLING_HELPER_NODES,
        .space_conversion = UFBX_SPACE_CONVERSION_MODIFY_GEOMETRY, .target_unit_meters = config->target_unit_meters,
        .handedness_conversion_axis = UFBX_MIRROR_AXIS_Z,
        .target_camera_axes = ufbx_axes_right_handed_y_up, .filename = {import->name, SIZE_MAX},
    };
    if (!fbx_axes(config->target_axes, &options.target_axes)) {
        return fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_PARSER, "invalid target coordinate axes");
    }
    ufbx_error error;
    const double start = fbx_time();
    ufbx_scene *source = ufbx_load_memory(data, size, &options, &error);
    if (source == NULL) {
        return fbx_ufbx_error(import, &error, SULFUR_FBX_DIAGNOSTIC_PARSER);
    }
    if (source->metadata.version == 0U || source->metadata.file_format != UFBX_FILE_FORMAT_FBX) {
        ufbx_free_scene(source);
        return fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_PARSER, "missing FBX version");
    }
    import->source = source;
    import->asset = calloc(1U, sizeof(*import->asset));
    const double convert_start = fbx_time();
    if (config->profile != NULL) {
        config->profile->parse_seconds = convert_start - start;
        config->profile->parser_bytes = source->metadata.temp_memory_used + source->metadata.result_memory_used;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (import->asset == NULL) {
        status = fbx_fail(import, SULFUR_STATUS_ALLOCATION_FAILED, SULFUR_FBX_DIAGNOSTIC_LIMIT, "cannot allocate FBX asset");
    } else {
        import->asset->bytes = sizeof(*import->asset);
        for (size_t i = 0U; i < source->metadata.warnings.count; ++i) {
            fbx_warn(import, SULFUR_FBX_DIAGNOSTIC_PARSER, source->metadata.warnings.data[i].description.data);
        }
        status = fbx_convert(import);
        if (config->profile != NULL) {
            config->profile->convert_seconds = fbx_time() - convert_start;
            config->profile->retained_bytes = import->asset->bytes;
        }
    }
    ufbx_free_scene(source);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_fbx_destroy(import->asset);
    } else {
        *out = import->asset;
    }
    return status;
}

sulfur_status fbx_read(int fd, size_t limit, sulfur_asset_resource *resource)
{
    return asset_file_resource_cached(fd,NULL,limit,false,NULL,resource,NULL);
}

static fbx_import fbx_init(const sulfur_fbx_configuration *config, sulfur_fbx_diagnostic *diagnostic, const char *name)
{
    fbx_import import = {.diagnostic = diagnostic, .name = name == NULL ? "<memory>" : name, .root = -1};
    if (config == NULL) {
        sulfur_fbx_configuration_default(&import.config);
    } else {
        import.config = *config;
    }
    if (diagnostic != NULL) {
        *diagnostic = (sulfur_fbx_diagnostic){0};
        snprintf(diagnostic->file, sizeof(diagnostic->file), "%s", import.name);
    }
    if (import.config.profile != NULL) {
        *import.config.profile = (sulfur_fbx_profile){0};
    }
    return import;
}

static char *resource_prefix(const char *source_name)
{
    if (source_name == NULL || source_name[0] == '/' || source_name[0] == '\\' || strchr(source_name, ':') != NULL) {
        return NULL;
    }
    const char *slash = strrchr(source_name, '/');
    const char *backslash = strrchr(source_name, '\\');
    if (backslash != NULL && (slash == NULL || backslash > slash)) slash = backslash;
    if (slash == NULL) return NULL;
    return strndup(source_name, (size_t)(slash - source_name));
}

sulfur_status sulfur_fbx_load_memory(const void *data, size_t size, const char *name, const sulfur_fbx_configuration *config,
    sulfur_fbx_diagnostic *diagnostic, sulfur_fbx **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    fbx_import import = fbx_init(config, diagnostic, name);
    if (import.config.asset_root != NULL && import.config.resolve == NULL && import.config.resolve_relative == NULL &&
        import.config.load_textures &&
        !asset_location_is_remote(name)) {
        import.root = open(import.config.asset_root, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (import.root < 0) {
            return fbx_fail(&import, SULFUR_STATUS_TRANSFER_FAILED, SULFUR_FBX_DIAGNOSTIC_RESOURCE, "cannot open asset root");
        }
    }
    if (import.root >= 0 || import.config.resolve != NULL) import.resource_prefix = resource_prefix(name);
    asset_load_scope scope = {0};
    const bool owner = asset_scope_begin(&scope);
    const sulfur_status status = fbx_load(&import, data, size, out);
    asset_scope_end(&scope, owner);
    free(import.resource_prefix);
    if (import.root >= 0) {
        close(import.root);
    }
    return status;
}

sulfur_status sulfur_fbx_load_file(const char *path, const sulfur_fbx_configuration *config, sulfur_fbx_diagnostic *diagnostic,
    sulfur_fbx **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    fbx_import import = fbx_init(config, diagnostic, path);
    if (path == NULL || *path == '\0') {
        return fbx_fail(&import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_RESOURCE, "missing FBX path");
    }
    if (strncasecmp(path, "file:", 5) == 0) {
        char *local;
        sulfur_status status = asset_file_uri_path(path, &local);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_fbx_load_file(local, config, diagnostic, out);
        }
        free(local);
        return status;
    }
    if (asset_location_is_uri(path)) {
        asset_load_scope scope = {0};
        const bool owner = asset_scope_begin(&scope);
        sulfur_asset_resource resource;
        sulfur_asset_location identity;
        sulfur_status status = asset_load_location(path, import.config.max_source_bytes, NULL, &resource, &identity);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_fbx_load_memory(resource.data, resource.size, identity.effective, config, diagnostic, out);
        } else {
            status = fbx_fail(&import, status, SULFUR_FBX_DIAGNOSTIC_RESOURCE,
                identity.failure_reason[0] != '\0' ? identity.failure_reason : sulfur_status_string(status));
        }
        sulfur_asset_resource_release(&resource);
        asset_scope_end(&scope, owner);
        return status;
    }
    sulfur_asset_resource resource = {0};
    const double read_start = import.config.profile != NULL ? fbx_time() : 0.;
    sulfur_status status = fbx_read(open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK), import.config.max_source_bytes, &resource);
    if (import.config.profile != NULL) import.config.profile->file_seconds = fbx_time() - read_start;
    if (status != SULFUR_STATUS_SUCCESS) {
        return fbx_fail(&import, status, status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_FBX_DIAGNOSTIC_LIMIT :
            SULFUR_FBX_DIAGNOSTIC_RESOURCE, "cannot read FBX source");
    }
    if (import.config.resolve_relative == NULL && import.config.resolve != NULL && import.config.load_textures)
        import.resource_prefix = resource_prefix(path);
    if (import.config.resolve == NULL && import.config.resolve_relative == NULL && import.config.load_textures) {
        char *parent = asset_parent_directory(path);
        if (parent == NULL) {
            status = fbx_fail(&import, SULFUR_STATUS_ALLOCATION_FAILED, SULFUR_FBX_DIAGNOSTIC_RESOURCE, "cannot allocate source directory");
        } else {
            import.root = open(import.config.asset_root != NULL ? import.config.asset_root : parent, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            if (import.root < 0) {
                status = fbx_fail(&import, SULFUR_STATUS_TRANSFER_FAILED, SULFUR_FBX_DIAGNOSTIC_RESOURCE, "cannot open asset root");
            }
            if (import.root >= 0 && import.config.asset_root != NULL) {
                char *root = realpath(import.config.asset_root, NULL);
                char *source = realpath(parent, NULL);
                if (root != NULL && source != NULL) {
                    const char *relative = asset_relative_path(root, source);
                    if (relative != NULL && *relative != '\0') {
                        import.resource_prefix = strdup(relative);
                        if (import.resource_prefix == NULL) status = fbx_fail(&import, SULFUR_STATUS_ALLOCATION_FAILED,
                            SULFUR_FBX_DIAGNOSTIC_RESOURCE, "cannot allocate relative source directory");
                    }
                }
                free(source);
                free(root);
            }
            free(parent);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = fbx_load(&import, resource.data, resource.size, out);
    }
    if (import.root >= 0) {
        close(import.root);
    }
    sulfur_asset_resource_release(&resource);
    free(import.resource_prefix);
    return status;
}
