#define _POSIX_C_SOURCE 200809L
#include <sulfur/format/fbx.h>
#include <sulfur/graphics_mesh.h>
#include <sulfur/input.h>
#include <sulfur/window.h>

#include <linux/input-event-codes.h>

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum { WIDTH = 1040, HEIGHT = 720 };

typedef struct viewer {
    const sulfur_scene_asset *scene;
    const sulfur_scene_asset *motion;
    sulfur_scene_instance *pose;
    sulfur_graphics_mesh **meshes;
    sulfur_graphics_mesh **variants;
    sulfur_graphics_mesh_deformer **deformers;
    uint32_t *binding;
    sulfur_animation_playback playback;
    sulfur_deformation_policy policy;
    uint64_t window_id;
    uint32_t clip, selected;
    float yaw, pitch, zoom, extent, morph;
    sulfur_vec3f center;
    bool rest, bones, camera, use_morph, reset_clip;
} viewer;

static sulfur_event_flow on_key(const void *payload, void *context)
{
    const sulfur_input_event *event = payload;
    viewer *view = context;
    if (event->window_id != view->window_id ||
        (event->kind != SULFUR_INPUT_KEY_PRESSED && event->kind != SULFUR_INPUT_KEY_REPEATED)) {
        return SULFUR_EVENT_CONTINUE;
    }
    switch (event->control_index) {
    case KEY_LEFT: view->yaw -= .12f; break;
    case KEY_RIGHT: view->yaw += .12f; break;
    case KEY_UP: view->pitch = fminf(1.5f, view->pitch + .08f); break;
    case KEY_DOWN: view->pitch = fmaxf(-1.5f, view->pitch - .08f); break;
    case KEY_MINUS: view->zoom = fminf(5.f, view->zoom * 1.12f); break;
    case KEY_EQUAL: view->zoom = fmaxf(.3f, view->zoom / 1.12f); break;
    case KEY_COMMA: view->playback.time -= .07; break;
    case KEY_DOT: view->playback.time += .07; break;
    case KEY_LEFTBRACE: view->playback.speed = fmax(-4., view->playback.speed - .25); break;
    case KEY_RIGHTBRACE: view->playback.speed = fmin(4., view->playback.speed + .25); break;
    case KEY_J: view->use_morph = true; view->morph = fmaxf(0.f, view->morph - .1f); break;
    case KEY_K: view->use_morph = true; view->morph = fminf(1.f, view->morph + .1f); break;
    default:
        if (event->kind != SULFUR_INPUT_KEY_PRESSED) break;
        switch (event->control_index) {
        case KEY_SPACE: view->rest = false; view->playback.paused = !view->playback.paused; break;
        case KEY_R: view->rest = true; view->playback.paused = true; view->use_morph = false; break;
        case KEY_B: view->bones = !view->bones; break;
        case KEY_C: view->camera = !view->camera; break;
        case KEY_G: view->policy = (sulfur_deformation_policy)((view->policy + 1U) % 3U); break;
        case KEY_TAB: ++view->clip; view->reset_clip = true; view->rest = false; break;
        case KEY_M: ++view->selected; break;
        default: break;
        }
        break;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status upload(viewer *view, sulfur_graphics_context *graphics)
{
    const sulfur_scene_asset *scene = view->scene;
    sulfur_status status = sulfur_scene_instance_create(scene, &view->pose);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    view->meshes = calloc(scene->mesh_count == 0U ? 1U : scene->mesh_count, sizeof(*view->meshes));
    view->variants = calloc(scene->node_count, sizeof(*view->variants));
    view->deformers = calloc(scene->node_count, sizeof(*view->deformers));
    if (view->meshes == NULL || view->variants == NULL || view->deformers == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_graphics_mesh *image_owner = NULL;
    for (uint32_t i = 0U; i < scene->mesh_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_mesh_asset *asset = &scene->meshes[i].geometry;
        if (asset->vertex_count == 0U) continue;
        status = image_owner != NULL ? sulfur_graphics_mesh_create_with_shared_images(image_owner, asset, &view->meshes[i]) :
            sulfur_graphics_mesh_create(graphics, asset, &view->meshes[i]);
        if (status == SULFUR_STATUS_SUCCESS && image_owner == NULL) image_owner = view->meshes[i];
    }
    sulfur_vec3f min = {INFINITY,INFINITY,INFINITY}, max = {-INFINITY,-INFINITY,-INFINITY};
    for (uint32_t i = 0U; i < scene->node_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_scene_node *node = &scene->nodes[i];
        if (node->mesh >= scene->mesh_count || view->meshes[node->mesh] == NULL) continue;
        const sulfur_scene_mesh *mesh = &scene->meshes[node->mesh];
        const sulfur_mesh_asset *asset = &mesh->geometry;
        sulfur_graphics_mesh *graphics_mesh = view->meshes[node->mesh];
        if (node->materials != NULL && mesh->material_slots != NULL) {
            uint32_t *ids = calloc(asset->section_count, sizeof(*ids));
            if (ids == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            bool changed = false;
            for (uint32_t j = 0U; j < asset->section_count; ++j) {
                status = sulfur_scene_instance_get_material(view->pose,i,j,&ids[j]);
                if (status != SULFUR_STATUS_SUCCESS) break;
                changed |= ids[j] != asset->sections[j].material;
            }
            if (status == SULFUR_STATUS_SUCCESS && changed) {
                status = sulfur_graphics_mesh_create_material_variant(graphics_mesh, asset, ids, asset->section_count,
                    &view->variants[i]);
                if (status == SULFUR_STATUS_SUCCESS) graphics_mesh = view->variants[i];
            }
            free(ids);
        }
        if (status == SULFUR_STATUS_SUCCESS && (mesh->skin != NULL || mesh->morph_count != 0U)) {
            status = sulfur_graphics_mesh_deformer_create(graphics_mesh, mesh, 0U, &view->deformers[i]);
        }
        sulfur_mat4f matrix;
        sulfur_scene_instance_get_node(view->pose, i, NULL, NULL, &matrix);
        for (unsigned corner = 0U; corner < 8U; ++corner) {
            const sulfur_vec3f p = {corner & 1U ? asset->bounds.box.max.x : asset->bounds.box.min.x,
                corner & 2U ? asset->bounds.box.max.y : asset->bounds.box.min.y,
                corner & 4U ? asset->bounds.box.max.z : asset->bounds.box.min.z};
            sulfur_vec3f world;
            if (sulfur_transform_point_f32(matrix, p, &world) == SULFUR_STATUS_SUCCESS) {
                min = (sulfur_vec3f){fminf(min.x,world.x), fminf(min.y,world.y), fminf(min.z,world.z)};
                max = (sulfur_vec3f){fmaxf(max.x,world.x), fmaxf(max.y,world.y), fmaxf(max.z,world.z)};
            }
        }
    }
    if (isfinite(min.x) && isfinite(max.x)) {
        view->center = sulfur_vec3f_scale(sulfur_vec3f_add(min,max),.5f);
        view->extent = fmaxf(.01f, .5f * sulfur_vec3f_length(sulfur_vec3f_sub(max,min)));
    }
    return status;
}

static const sulfur_animation_clip *sample_pose(viewer *view, double delta, sulfur_status *status)
{
    const uint32_t local_count = view->scene->clip_count;
    const uint32_t clip_count = local_count + (view->motion != NULL ? view->motion->clip_count : 0U);
    if (clip_count == 0U || view->rest) {
        sulfur_scene_instance_reset(view->pose);
        *status = sulfur_scene_instance_update(view->pose);
        return NULL;
    }
    view->clip %= clip_count;
    const bool external = view->clip >= local_count;
    const sulfur_animation_clip *clip = external ? &view->motion->clips[view->clip - local_count] : &view->scene->clips[view->clip];
    if (view->reset_clip) {
        view->playback.time = clip->start;
        view->reset_clip = false;
        if (external) {
            *status = sulfur_animation_bind(view->motion, clip, view->scene, NULL, view->binding, view->motion->node_count);
            if (*status != SULFUR_STATUS_SUCCESS) return clip;
        }
    }
    view->playback.time = fmax(clip->start, fmin(clip->end, view->playback.time));
    *status = sulfur_animation_playback_advance(clip, delta, &view->playback);
    const sulfur_animation_sample sample = {clip, view->playback.time, external ? view->binding : NULL,
        external ? view->motion->node_count : 0U};
    if (*status == SULFUR_STATUS_SUCCESS) *status = sulfur_animation_apply(view->pose, &sample, NULL, 0.f);
    return clip;
}

static sulfur_status camera_matrices(const viewer *view, float aspect, sulfur_mat4f *camera, sulfur_mat4f *projection)
{
    if (view->camera) {
        for (uint32_t i = 0U; i < view->scene->node_count; ++i) {
            const uint32_t index = view->scene->nodes[i].camera;
            if (index >= view->scene->camera_count) continue;
            const sulfur_scene_camera *c = &view->scene->cameras[index];
            sulfur_mat4f world;
            sulfur_scene_instance_get_node(view->pose, i, NULL, &world, NULL);
            sulfur_status status = sulfur_mat4f_inverse(world, camera);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            const float w = c->orthographic_size.x * .5f, h = c->orthographic_size.y * .5f;
            return c->orthographic ? sulfur_transform_orthographic_f32(-w,w,-h,h,c->near_plane,c->far_plane,projection) :
                sulfur_transform_perspective_f32(c->vertical_fov, aspect, c->near_plane, c->far_plane, projection);
        }
    }
    const sulfur_mat4f rotation = sulfur_mat4f_mul(sulfur_transform_rotate_x_f32(view->pitch),
        sulfur_transform_rotate_y_f32(view->yaw));
    *camera = sulfur_mat4f_mul(sulfur_transform_translation_f32((sulfur_vec3f){0,0,-3.3f * view->extent * view->zoom}),
        sulfur_mat4f_mul(rotation, sulfur_transform_translation_f32(sulfur_vec3f_scale(view->center,-1.f))));
    return sulfur_transform_perspective_f32(.72f, aspect, .02f * view->extent, 100.f * view->extent, projection);
}

static size_t lights(const viewer *view, sulfur_graphics_light *out, size_t capacity)
{
    size_t count = 1U;
    out[0] = (sulfur_graphics_light){.type = SULFUR_GRAPHICS_LIGHT_AMBIENT, .enabled = true, .color = {1,1,1}, .intensity = 1.f};
    for (uint32_t i = 0U; i < view->scene->node_count && count < capacity; ++i) {
        const uint32_t id = view->scene->nodes[i].light;
        if (id >= view->scene->light_count) continue;
        const sulfur_scene_light *s = &view->scene->lights[id];
        if (!s->enabled || s->type == SULFUR_SCENE_LIGHT_UNSUPPORTED) continue;
        sulfur_mat4f world;
        sulfur_scene_instance_get_node(view->pose, i, NULL, &world, NULL);
        out[count++] = (sulfur_graphics_light){.type = s->type == SULFUR_SCENE_LIGHT_POINT ? SULFUR_GRAPHICS_LIGHT_POINT :
            s->type == SULFUR_SCENE_LIGHT_SPOT ? SULFUR_GRAPHICS_LIGHT_SPOT : SULFUR_GRAPHICS_LIGHT_DIRECTIONAL,
            .position = {world.m[3],world.m[7],world.m[11]}, .direction = sulfur_transform_direction_f32(world, s->direction),
            .color = s->color, .intensity = s->intensity, .enabled = true, .inner_cone = s->inner_cone,
            .outer_cone = s->outer_cone, .range = s->range > 0.f ? s->range : 20.f * view->extent};
    }
    if (count == 1U && capacity > 1U) {
        out[count++] = (sulfur_graphics_light){.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .enabled = true,
            .color = {.92f,.95f,1.f}, .direction = {-.4f,-.6f,-1.f}, .intensity = .85f};
    }
    return count;
}

static sulfur_status draw_bones(sulfur_graphics_target *target, const viewer *view,
    sulfur_mat4f projection, float width, float height)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const sulfur_graphics_color accent = {.25f,.95f,.76f,1.f};
    for (uint32_t i = 0U; i < view->scene->node_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_scene_node *node = &view->scene->nodes[i];
        if (!node->joint || node->parent == UINT32_MAX) continue;
        sulfur_mat4f m, p;
        sulfur_scene_instance_get_node(view->pose, i, NULL, &m, NULL);
        sulfur_scene_instance_get_node(view->pose, node->parent, NULL, &p, NULL);
        const sulfur_vec4f a = sulfur_mat4f_mul_vec(projection, (sulfur_vec4f){m.m[3],m.m[7],m.m[11],1.f});
        const sulfur_vec4f b = sulfur_mat4f_mul_vec(projection, (sulfur_vec4f){p.m[3],p.m[7],p.m[11],1.f});
        if (a.w <= .001f || b.w <= .001f) continue;
        const float x = (a.x / a.w + 1.f) * width * .5f, y = (a.y / a.w + 1.f) * height * .5f;
        status = sulfur_graphics_stroke_line(target, x,y, (b.x / b.w + 1.f) * width * .5f,
            (b.y / b.w + 1.f) * height * .5f, 2.f, accent);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_fill_rect(target,x-3.f,y-3.f,6.f,6.f,accent);
    }
    return status;
}

static sulfur_status draw(sulfur_graphics_target *target, viewer *view, float width, float height, double elapsed)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const sulfur_animation_clip *clip = sample_pose(view, elapsed, &status);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_graphics_light illumination[8];
    sulfur_graphics_mesh_draw params = {.lights = illumination, .light_count = lights(view, illumination, 8U),
        .depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
    status = camera_matrices(view, width / height, &params.view, &params.projection);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_clear(target, (sulfur_graphics_color){.035f,.048f,.077f,1.f});
    const uint32_t selected = view->selected % (view->scene->mesh_count + 1U);
    for (uint32_t i = 0U; i < view->scene->node_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_scene_node *node = &view->scene->nodes[i];
        if (!node->visible || node->mesh >= view->scene->mesh_count || (selected != 0U && node->mesh + 1U != selected)) continue;
        sulfur_graphics_mesh *mesh = view->variants[i] != NULL ? view->variants[i] : view->meshes[node->mesh];
        if (mesh == NULL) continue;
        sulfur_scene_instance_get_node(view->pose, i, NULL, NULL, &params.model);
        const float *m = params.model.m;
        const sulfur_vec3f x = {m[0],m[4],m[8]}, y = {m[1],m[5],m[9]}, z = {m[2],m[6],m[10]};
        params.depth.clockwise_front = sulfur_vec3f_dot(x, sulfur_vec3f_cross(y,z)) < 0.f;
        params.deformer = view->deformers[i];
        if (view->use_morph) {
            const sulfur_scene_mesh *source = &view->scene->meshes[node->mesh];
            if (source->morph_count != 0U) {
                const sulfur_scene_morph *morph = &source->morphs[0];
                status = sulfur_scene_instance_set_morph(view->pose, i, 0U,
                    morph->min_weight + (morph->max_weight - morph->min_weight) * view->morph);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && params.deformer != NULL) {
            status = sulfur_graphics_mesh_deformer_update(view->deformers[i], view->pose, i, view->policy, NULL);
        }
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_draw_mesh(target, mesh, &params);
    }
    if (status == SULFUR_STATUS_SUCCESS && view->bones) {
        status = draw_bones(target, view, sulfur_mat4f_mul(params.projection, params.view), width, height);
    }
    const sulfur_graphics_color label = {.84f,.90f,.97f,1.f};
    if (status == SULFUR_STATUS_SUCCESS) {
        char text[224];
        const char *const modes[] = {"Auto", "CPU", "Vulkan Compute"};
        snprintf(text,sizeof(text),"%s  ·  %.2fs  ·  %+.2f×  ·  %s", clip != NULL ? clip->name : "Rest pose",
            clip != NULL ? view->playback.time - clip->start : 0., view->playback.speed, modes[view->policy]);
        status = sulfur_graphics_draw_text(target,text,20.f,30.f,20.f,width-40.f,label);
    }
    if (status == SULFUR_STATUS_SUCCESS && width >= 660.f) {
        status = sulfur_graphics_draw_text(target,
            "Arrows orbit · +/- zoom · Tab clip · M mesh · Space play · [,] speed · <,> seek · R rest · B bones · J/K morph · G compute · C camera",
            20.f,height-18.f,12.f,width-40.f,label);
    }
    return status;
}

static sulfur_status release(viewer *view, sulfur_status status)
{
    for (uint32_t i = 0U; i < view->scene->node_count; ++i) {
        if (view->deformers != NULL && view->deformers[i] != NULL) {
            const sulfur_status done = sulfur_graphics_mesh_deformer_destroy(view->deformers[i]);
            if (status == SULFUR_STATUS_SUCCESS) status = done;
        }
        if (view->variants != NULL && view->variants[i] != NULL) {
            const sulfur_status done = sulfur_graphics_mesh_destroy(view->variants[i]);
            if (status == SULFUR_STATUS_SUCCESS) status = done;
        }
    }
    for (uint32_t i = view->scene->mesh_count; view->meshes != NULL && i != 0U; --i) {
        if (view->meshes[i - 1U] != NULL) {
            const sulfur_status done = sulfur_graphics_mesh_destroy(view->meshes[i - 1U]);
            if (status == SULFUR_STATUS_SUCCESS) status = done;
        }
    }
    free(view->deformers);
    free(view->variants);
    free(view->meshes);
    free(view->binding);
    sulfur_scene_instance_destroy(view->pose);
    return status;
}

int main(int argc, char **argv)
{
    const char *path = NULL, *animation = NULL;
    bool headless = false, inspect = false;
    size_t limit = 0U;
    viewer view = {.zoom = 1.f, .yaw = .16f, .extent = 1.f, .reset_clip = true, .playback = {.speed = 1., .loop = true}};
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i],"--headless") == 0) headless = true;
        else if (strcmp(argv[i],"--inspect") == 0) inspect = true;
        else if (strcmp(argv[i],"--gpu") == 0) view.policy = SULFUR_DEFORMATION_VULKAN;
        else if (strcmp(argv[i],"--cpu") == 0) view.policy = SULFUR_DEFORMATION_CPU;
        else if (strcmp(argv[i],"--animation") == 0 && i + 1 < argc) animation = argv[++i];
        else if (strcmp(argv[i],"--frames") == 0 && i + 1 < argc && argv[i + 1][0] != '-') {
            errno = 0;
            char *end;
            const unsigned long long parsed = strtoull(argv[++i], &end, 10);
            if (errno != 0 || *end != '\0' || parsed == 0U || parsed > SIZE_MAX) return 2;
            limit = (size_t)parsed;
        } else if (path == NULL && argv[i][0] != '-') path = argv[i];
        else {
            fputs("Usage: fbx [FILE] [--animation FILE] [--inspect] [--headless] [--cpu | --gpu] [--frames N]\n",stderr);
            return 2;
        }
    }
    const char *directory = getenv(path == NULL ? "BUILD_WORKSPACE_DIRECTORY" : "BUILD_WORKING_DIRECTORY");
    if (directory != NULL && chdir(directory) != 0) return 1;
    if (path == NULL) {
        path = "examples/graphics/fbx_gallery.fbx";
        if (animation == NULL) animation = "examples/graphics/fbx_motion.fbx";
    }
    if (headless && limit == 0U) limit = 1U;
    sulfur_fbx *file = NULL, *motion = NULL;
    sulfur_fbx_diagnostic diagnostic;
    sulfur_status status = sulfur_fbx_load_file(path,NULL,&diagnostic,&file);
    if (status == SULFUR_STATUS_SUCCESS && animation != NULL) {
        sulfur_fbx_config options;
        sulfur_fbx_config_default(&options);
        options.load_geometry = false;
        status = sulfur_fbx_load_file(animation,&options,&diagnostic,&motion);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr,"%s: %s (%s)\n",diagnostic.file,diagnostic.reason,sulfur_status_string(status));
        sulfur_fbx_destroy(file);
        return 1;
    }
    view.scene = sulfur_fbx_get_scene(file);
    view.motion = sulfur_fbx_get_scene(motion);
    if (inspect) {
        printf("%s\n%u nodes, %u meshes, %u cameras, %u lights\n",path,view.scene->node_count,view.scene->mesh_count,
            view.scene->camera_count,view.scene->light_count);
        for (uint32_t i=0U;i<view.scene->clip_count;++i) {
            const sulfur_animation_clip *clip = &view.scene->clips[i];
            printf("%s  %.3f seconds  %u tracks\n",clip->name,clip->end-clip->start,clip->track_count);
        }
        sulfur_fbx_destroy(motion);
        sulfur_fbx_destroy(file);
        return 0;
    }
    if (view.motion != NULL) {
        view.binding = calloc(view.motion->node_count, sizeof(*view.binding));
        if (view.binding == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *offscreen = NULL;
    sulfur_window_context *windows = NULL;
    sulfur_window *window = NULL;
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    if (status == SULFUR_STATUS_SUCCESS && headless) {
        status = sulfur_graphics_context_create(&graphics);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_offscreen_target_create(graphics,WIDTH,HEIGHT,&offscreen);
    } else if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_window_config config;
        sulfur_window_config_default(&config);
        config.title = "Sulfur FBX Gallery";
        config.width = WIDTH;
        config.height = HEIGHT;
        config.min_width = 640U;
        config.min_height = 460U;
        status = sulfur_window_context_create(&windows);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_create(windows,&config,&window);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_context_get_graphics(windows,&graphics);
        sulfur_window_info info;
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_get_info(window,&info);
        if (status == SULFUR_STATUS_SUCCESS) {
            view.window_id = info.id;
            status = sulfur_event_context_create(NULL,&events);
        }
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_create(events,NULL,&loop);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_attach_event_loop(windows,loop);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_context_create(&input);
        sulfur_event_subscription subscription;
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_on(events,&sulfur_input_event_type,0,on_key,&view,&subscription);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_attach_input(windows,input);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = upload(&view,graphics);
    const struct timespec delay = {.tv_nsec = 16666667L};
    size_t frames = 0U;
    while (status == SULFUR_STATUS_SUCCESS && (limit == 0U || frames < limit)) {
        sulfur_window_info info = {.logical_width = WIDTH,.logical_height = HEIGHT};
        sulfur_graphics_target *target = offscreen;
        if (window != NULL) {
            status = sulfur_event_loop_poll(loop);
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_dispatch(loop,0U,NULL);
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_get_info(window,&info);
            if (status != SULFUR_STATUS_SUCCESS || sulfur_window_should_close(window)) break;
            if (info.minimized || info.logical_width == 0U || info.logical_height == 0U) {
                nanosleep(&delay,NULL);
                continue;
            }
            status = sulfur_window_frame_begin(window,&target);
        } else {
            status = sulfur_graphics_begin(target,WIDTH,HEIGHT,1U);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = draw(target,&view,(float)info.logical_width,(float)info.logical_height,1./60.);
            const sulfur_status done = window != NULL ? sulfur_window_frame_end(window) : sulfur_graphics_end(target);
            if (status == SULFUR_STATUS_SUCCESS) status = done;
            ++frames;
        }
        if (window != NULL) nanosleep(&delay,NULL);
    }
    const sulfur_status close_status = sulfur_window_destroy_checked(window);
    if (status == SULFUR_STATUS_SUCCESS) status = close_status;
    sulfur_graphics_target_destroy(offscreen);
    status = release(&view,status);
    const sulfur_status end = windows != NULL ? sulfur_window_context_destroy_checked(windows) :
        graphics != NULL ? sulfur_graphics_context_destroy(graphics) : SULFUR_STATUS_SUCCESS;
    if (status == SULFUR_STATUS_SUCCESS) status = end;
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    sulfur_fbx_destroy(motion);
    sulfur_fbx_destroy(file);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr,"FBX rendering failed: %s\n",sulfur_status_string(status));
        return 1;
    }
    printf("Rendered %zu FBX frames %s\n",frames,headless ? "offscreen" : "on Wayland");
    return 0;
}
