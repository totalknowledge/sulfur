#define _POSIX_C_SOURCE 200809L
#include "platform/platform_internal.h"
#ifndef _WIN32
#include <unistd.h>
#endif
#include "examples/graphics/gallery_arrows.h"

#include <sulfur/format/model.h>
#include <sulfur/format/scene_document.h>
#include <sulfur/graphics_scene.h>
#include <sulfur/input.h>
#include <sulfur/ui.h>
#include <sulfur/window.h>

#include "input/input_codes.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { WIDTH = 1040, HEIGHT = 720 };

typedef struct viewer {
    sulfur_scene_document *document;
    sulfur_scene_document_runtime *runtime;
    double now;
    const sulfur_scene_asset *scene;
    const sulfur_scene_asset *motion;
    sulfur_scene_instance *pose;
    sulfur_graphics_scene_renderer *renderer;
    uint32_t *binding;
    sulfur_animation_playback playback;
    uint64_t window_id;
    uint32_t clip, selected;
    float yaw, pitch, zoom, extent, morph;
    sulfur_vec3d center;
    bool rest, bones, camera, use_morph, reset_clip, animated, playback_changed;
    sulfur_ui_button *arrows[2];
} viewer;

static uint32_t clip_count(const viewer *view)
{
    return view->scene->clip_count + (view->motion != NULL ? view->motion->clip_count : 0U);
}

static void select_clip(viewer *view, bool previous)
{
    const uint32_t count = clip_count(view);
    if (count == 0) return;
    view->clip = (view->clip + count + (previous ? -1 : 1)) % count;
    view->reset_clip = true;
    view->rest = false;
}

static sulfur_event_flow on_arrow(const void *payload, void *context)
{
    const sulfur_ui_event *event = payload;
    viewer *view = context;
    if (event->kind != SULFUR_UI_ACTIVATED) return SULFUR_EVENT_CONTINUE;
    for (unsigned i = 0; i < 2; ++i) {
        if (event->control_id == sulfur_ui_control_id(sulfur_ui_button_control(view->arrows[i]))) {
            select_clip(view, i == 0);
            return SULFUR_EVENT_STOP;
        }
    }
    return SULFUR_EVENT_CONTINUE;
}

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
    case KEY_COMMA: view->playback.time -= .07; view->playback_changed = true; break;
    case KEY_DOT: view->playback.time += .07; view->playback_changed = true; break;
    case KEY_LEFTBRACE: view->playback.speed = fmax(-4., view->playback.speed - .25); view->playback_changed = true; break;
    case KEY_RIGHTBRACE: view->playback.speed = fmin(4., view->playback.speed + .25); view->playback_changed = true; break;
    case KEY_J: view->use_morph = true; view->morph = fmaxf(0.f, view->morph - .1f); break;
    case KEY_K: view->use_morph = true; view->morph = fminf(1.f, view->morph + .1f); break;
    default:
        if (event->kind != SULFUR_INPUT_KEY_PRESSED) break;
        switch (event->control_index) {
        case KEY_SPACE: view->rest = false; view->playback.paused = !view->playback.paused; view->playback_changed = true; break;
        case KEY_R: view->rest = true; view->playback.paused = true; view->use_morph = false; break;
        case KEY_B: view->bones = !view->bones; break;
        case KEY_C: view->camera = !view->camera; break;
        case KEY_PAGEUP: select_clip(view, true); break;
        case KEY_PAGEDOWN:
        case KEY_TAB: select_clip(view, false); break;
        case KEY_M: ++view->selected; break;
        default: break;
        }
        break;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status prepare(viewer *view, sulfur_graphics_context *graphics)
{
    sulfur_status status = sulfur_scene_document_instance_create(view->document, &view->pose);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_scene_renderer_create(graphics,view->pose,&view->renderer);
    }
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_scene_document_runtime_create(view->document, view->pose, NULL, &view->runtime);
    sulfur_aabbd bounds;
    bool found;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_visible_bounds(view->pose,&bounds,&found);
    if (status == SULFUR_STATUS_SUCCESS && found) {
        sulfur_scene_camera_pose frame = {.orientation = {.w = 1}, .vertical_fov = .72f};
        status = sulfur_scene_camera_frame(&frame, bounds, (float)WIDTH / HEIGHT);
        if (status == SULFUR_STATUS_SUCCESS) {
            view->center = frame.pivot;
            view->extent = (float)fmax(.01, sulfur_vec3d_length(sulfur_vec3d_sub(frame.origin, frame.pivot)) / 3.3);
        }
    }
    return status;
}

static const sulfur_animation_clip *sample_pose(viewer *view, double delta, sulfur_status *status)
{
    const uint32_t local_count = view->scene->clip_count;
    const uint32_t count = clip_count(view);
    if (count == 0U || view->rest) {
        if (view->animated) {
            sulfur_scene_instance_reset(view->pose);
            view->animated = false;
        }
        *status = sulfur_scene_document_runtime_play_animation(view->runtime, SULFUR_SCENE_DOCUMENT_NONE, NULL);
        if (*status == SULFUR_STATUS_SUCCESS)
            *status = sulfur_scene_document_runtime_step(view->runtime, view->now, 1.f);
        return NULL;
    }
    view->animated = true;
    view->clip %= count;
    const bool external = view->clip >= local_count;
    const sulfur_animation_clip *clip = external ? &view->motion->clips[view->clip - local_count] : &view->scene->clips[view->clip];
    if (view->reset_clip) {
        view->playback.time = clip->start;
        view->reset_clip = false;
        view->playback_changed = true;
        if (external) {
            *status = sulfur_animation_bind(view->motion, clip, view->scene, NULL, view->binding, view->motion->node_count);
            if (*status != SULFUR_STATUS_SUCCESS) return clip;
        }
    }
    view->playback.time = fmax(clip->start, fmin(clip->end, view->playback.time));
    if (!external) {
        if (view->playback_changed) {
            *status = sulfur_scene_document_runtime_play_animation(view->runtime, view->clip, &view->playback);
            view->playback_changed = false;
        }
        if (*status == SULFUR_STATUS_SUCCESS)
            *status = sulfur_scene_document_runtime_step(view->runtime, view->now + delta, 1.f);
        if (*status == SULFUR_STATUS_SUCCESS) {
            float weight;
            *status = sulfur_scene_document_runtime_get_animation(view->runtime, view->clip, &view->playback, &weight);
        }
        view->now += delta;
        return clip;
    }
    *status = sulfur_scene_document_runtime_play_animation(view->runtime, SULFUR_SCENE_DOCUMENT_NONE, NULL);
    if (*status != SULFUR_STATUS_SUCCESS) return clip;
    view->now += delta;
    *status = sulfur_scene_document_runtime_step(view->runtime, view->now, 1.f);
    if (*status != SULFUR_STATUS_SUCCESS) return clip;
    *status = sulfur_animation_playback_advance(clip, delta, &view->playback);
    const sulfur_animation_sample sample = {.clip = clip, .time = view->playback.time,
        .node_mapping = external ? view->binding : NULL, .mapping_count = external ? view->motion->node_count : 0U};
    if (*status == SULFUR_STATUS_SUCCESS) *status = sulfur_animation_apply(view->pose, &sample, NULL, 0.f);
    return clip;
}

static sulfur_status camera_matrices(const viewer *view, float aspect, sulfur_graphics_scene_camera *camera)
{
    if (view->camera) {
        for (uint32_t i = 0U; i < view->scene->node_count; ++i) {
            uint32_t index;
            if (sulfur_scene_instance_get_associations(view->pose,i,NULL,&index,NULL) == SULFUR_STATUS_SUCCESS &&
                index != UINT32_MAX) {
                return sulfur_graphics_scene_camera_prepare(view->pose,i,aspect,camera);
            }
        }
    }
    const sulfur_mat4f rotation = sulfur_mat4f_multiply(sulfur_transform_rotate_x_f32(view->pitch),
        sulfur_transform_rotate_y_f32(view->yaw));
    camera->view = sulfur_mat4f_multiply(
        sulfur_transform_translation_f32((sulfur_vec3f){0,0,-3.3f*view->extent*view->zoom}),rotation);
    camera->origin = view->center;
    camera->near_plane = .02f*view->extent;
    camera->far_plane = 100.f*view->extent;
    return sulfur_transform_perspective_f32(.72f,aspect,camera->near_plane,camera->far_plane,&camera->projection);
}

static sulfur_status draw_bones(sulfur_graphics_target *target, const viewer *view,
    const sulfur_graphics_scene_camera *camera, float width, float height)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const sulfur_graphics_color accent = {.25f,.95f,.76f,1.f};
    const sulfur_mat4f projection = sulfur_mat4f_multiply(camera->projection,camera->view);
    for (uint32_t i = 0U; i < view->scene->node_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_scene_node *node = &view->scene->nodes[i];
        if (!node->joint || node->parent == UINT32_MAX) continue;
        sulfur_mat4d m, p;
        status = sulfur_scene_instance_get_world_f64(view->pose,i,&m,NULL);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_get_world_f64(view->pose,node->parent,&p,NULL);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        const sulfur_vec4f a = sulfur_mat4f_mul_vec(projection,(sulfur_vec4f){(float)(m.m[3]-camera->origin.x),
            (float)(m.m[7]-camera->origin.y),(float)(m.m[11]-camera->origin.z),1.f});
        const sulfur_vec4f b = sulfur_mat4f_mul_vec(projection,(sulfur_vec4f){(float)(p.m[3]-camera->origin.x),
            (float)(p.m[7]-camera->origin.y),(float)(p.m[11]-camera->origin.z),1.f});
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
    if (view->use_morph) {
        for (uint32_t i = 0U; i < view->scene->node_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            const sulfur_scene_mesh *source = sulfur_scene_node_mesh(view->pose,i);
            if (source != NULL && source->morph_count != 0U) {
                const sulfur_scene_morph *morph = &source->morphs[0];
                status = sulfur_scene_instance_set_morph(view->pose,i,0U,
                    morph->min_weight+(morph->max_weight-morph->min_weight)*view->morph);
            }
        }
    }
    const sulfur_graphics_light fill = {.type=SULFUR_LIGHT_AMBIENT,.enabled=true,.color={1,1,1},.intensity=1.f};
    const sulfur_graphics_light fallback = {.type=SULFUR_LIGHT_DIRECTIONAL,.enabled=true,.color={.92f,.95f,1.f},
        .direction={-.4f,-.6f,-1.f},.intensity=.85f};
    sulfur_graphics_scene_draw params = {.additional_lights=&fill,.additional_light_count=1U,
        .fallback_lights=&fallback,.fallback_light_count=1U,.shadow_atlas_size=2048U,
        .mesh_filter=view->selected%(view->scene->mesh_count+1U),
        .depth={.test=true,.write=true,.cull=SULFUR_GRAPHICS_CULL_BACK}};
    if (status == SULFUR_STATUS_SUCCESS) status = camera_matrices(view,width/height,&params.camera);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_scene_renderer_prepare(view->renderer, SULFUR_DEFORMATION_AUTO);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_clear(target,(sulfur_graphics_color){.035f,.048f,.077f,1.f});
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_scene_renderer_draw(view->renderer,target,&params);
    if (status == SULFUR_STATUS_SUCCESS && view->bones) status = draw_bones(target,view,&params.camera,width,height);
    const sulfur_graphics_color label = {.84f,.90f,.97f,1.f};
    if (status == SULFUR_STATUS_SUCCESS) {
        char text[224];
        if (clip != NULL) {
            snprintf(text, sizeof(text), "%u / %u   %s  ·  %.2fs  ·  %+.2f×",
                view->clip + 1, clip_count(view), clip->name, view->playback.time - clip->start, view->playback.speed);
        } else {
            snprintf(text, sizeof(text), "Rest pose");
        }
        const float x = view->arrows[0] != NULL ? 112.f : 20.f;
        status = sulfur_graphics_draw_text(target, text, x, 35.f, 19.f, width - x - 20.f, label);
    }
    if (status == SULFUR_STATUS_SUCCESS && width >= 660.f) {
        status = sulfur_graphics_draw_text(target,
            "Arrows orbit · +/- zoom · Tab clip · M mesh · Space play · [,] speed · <,> seek · R rest · B bones · J/K morph · C camera",
            20.f,height-18.f,12.f,width-40.f,label);
    }
    return status;
}

static sulfur_status release(viewer *view, sulfur_status status)
{
    if (view->renderer != NULL) {
        const sulfur_status released = sulfur_graphics_scene_renderer_destroy(view->renderer);
        if (status == SULFUR_STATUS_SUCCESS) status = released;
    }
    free(view->binding);
    sulfur_scene_document_runtime_destroy(view->runtime);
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
        else if (strcmp(argv[i],"--gpu") == 0 || strcmp(argv[i],"--cpu") == 0)
            fputs("Using automatic deformation placement.\n", stderr);
        else if (strcmp(argv[i],"--animation") == 0 && i + 1 < argc) animation = argv[++i];
        else if (strcmp(argv[i],"--frames") == 0 && i + 1 < argc && argv[i + 1][0] != '-') {
            errno = 0;
            char *end;
            const unsigned long long parsed = strtoull(argv[++i], &end, 10);
            if (errno != 0 || *end != '\0' || parsed == 0U || parsed > SIZE_MAX) return 2;
            limit = (size_t)parsed;
        } else if (path == NULL && argv[i][0] != '-') path = argv[i];
        else {
            fputs("Usage: fbx [FILE] [--animation FILE] [--inspect] [--headless] [--frames N]\n",stderr);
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
    sulfur_scene_document *motion = NULL;
    sulfur_status status = sulfur_scene_load(path, &view.document);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "%s: %s\n", path, sulfur_status_string(status));
        return 1;
    }
    sulfur_scene_document_diagnostic diagnostic = {0};
    if (status == SULFUR_STATUS_SUCCESS && animation != NULL) {
        sulfur_fbx_configuration options;
        sulfur_fbx_configuration_default(&options);
        options.load_geometry = false;
        const sulfur_model_configuration adapters = {.fbx = &options};
        const sulfur_scene_document_configuration settings = {.model = &adapters};
        status = sulfur_scene_document_load_location(animation, &settings, &diagnostic, &motion);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr,"%s: %s (%s)\n",diagnostic.source,diagnostic.reason,sulfur_status_string(status));
        sulfur_scene_document_destroy(view.document);
        return 1;
    }
    view.scene = sulfur_scene_document_get_scene(view.document);
    view.motion = sulfur_scene_document_get_scene(motion);
    if (inspect) {
        printf("%s\n%u nodes, %u meshes, %u cameras, %u lights\n",path,view.scene->node_count,view.scene->mesh_count,
            view.scene->camera_count,view.scene->light_count);
        for (uint32_t i=0U;i<view.scene->clip_count;++i) {
            const sulfur_animation_clip *clip = &view.scene->clips[i];
            printf("%s  %.3f seconds  %u tracks\n",clip->name,clip->end-clip->start,clip->track_count);
        }
        sulfur_scene_document_destroy(motion);
        sulfur_scene_document_destroy(view.document);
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
    sulfur_ui_context *ui = NULL;
    sulfur_visual *arrows[2] = {0};
    if (status == SULFUR_STATUS_SUCCESS && headless) {
        status = sulfur_graphics_context_create(&graphics);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_offscreen_target_create(graphics,WIDTH,HEIGHT,&offscreen);
    } else if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_window_configuration config;
        sulfur_window_configuration_default(&config);
        config.title = "Sulfur FBX Gallery";
        config.width = WIDTH;
        config.height = HEIGHT;
        config.min_width = 640U;
        config.min_height = 460U;
        status = sulfur_window_context_create(&windows);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_create(windows,&config,&window);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_context_get_graphics(windows,&graphics);
        sulfur_window_information info;
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_get_information(window,&info);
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
        if (status == SULFUR_STATUS_SUCCESS && clip_count(&view) > 1) {
            const sulfur_ui_configuration settings = {.events = events, .loop = loop, .input = input,
                .graphics = graphics, .context_id = 1, .window_id = view.window_id,
                .width = WIDTH, .height = HEIGHT};
            status = sulfur_ui_context_create(&settings, &ui);
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_set_theme(ui, SULFUR_UI_THEME_DARK);
            for (unsigned i = 0; i < 2 && status == SULFUR_STATUS_SUCCESS; ++i) {
                status = sulfur_ui_button_create(ui, &view.arrows[i]);
                if (status == SULFUR_STATUS_SUCCESS) status = gallery_arrow_button(view.arrows[i], i == 0, &arrows[i]);
                if (status == SULFUR_STATUS_SUCCESS)
                    status = sulfur_ui_button_set_bounds(view.arrows[i], (sulfur_ui_rect){12 + 45 * i, 12, 40, 38});
                if (status == SULFUR_STATUS_SUCCESS)
                    status = sulfur_ui_control_set_accessibility(sulfur_ui_button_control(view.arrows[i]),
                        i == 0 ? "Previous clip" : "Next clip", NULL);
            }
            if (status == SULFUR_STATUS_SUCCESS)
                status = sulfur_event_on(events, &sulfur_ui_event_type, 0, on_arrow, &view, &subscription);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) status = prepare(&view,graphics);
    const struct timespec delay = {.tv_nsec = 16666667L};
    size_t frames = 0U;
    while (status == SULFUR_STATUS_SUCCESS && (limit == 0U || frames < limit)) {
        sulfur_window_information info = {.logical_width = WIDTH,.logical_height = HEIGHT};
        sulfur_graphics_target *target = offscreen;
        if (window != NULL) {
            status = sulfur_event_loop_poll(loop);
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_dispatch(loop,0U,NULL);
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_get_information(window,&info);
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
            if (status == SULFUR_STATUS_SUCCESS && ui != NULL)
                status = sulfur_ui_set_region(ui, view.window_id, 0, 0, info.logical_width, info.logical_height);
            if (status == SULFUR_STATUS_SUCCESS && ui != NULL)
                status = sulfur_ui_render(ui, target, info.display_scale);
            bool presented = window == NULL;
            const sulfur_status done = window != NULL ? sulfur_window_frame_present(window, &presented) :
                sulfur_graphics_end(target);
            if (status == SULFUR_STATUS_SUCCESS) status = done;
            frames += presented;
        }
        if (window != NULL) nanosleep(&delay,NULL);
    }
    const sulfur_status close_status = sulfur_window_destroy_checked(window);
    if (status == SULFUR_STATUS_SUCCESS) status = close_status;
    sulfur_graphics_target_destroy(offscreen);
    status = release(&view,status);
    sulfur_ui_context_destroy(ui);
    for (unsigned i = 0; i < 2; ++i) sulfur_visual_destroy(arrows[i]);
    const sulfur_status end = windows != NULL ? sulfur_window_context_destroy_checked(windows) :
        graphics != NULL ? sulfur_graphics_context_destroy(graphics) : SULFUR_STATUS_SUCCESS;
    if (status == SULFUR_STATUS_SUCCESS) status = end;
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    sulfur_scene_document_destroy(motion);
    sulfur_scene_document_destroy(view.document);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr,"FBX rendering failed: %s\n",sulfur_status_string(status));
        return 1;
    }
    printf("Rendered %zu FBX frames %s\n",frames,headless ? "offscreen" : "in a native window");
    return 0;
}
