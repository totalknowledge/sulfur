#define _XOPEN_SOURCE 700
#include "platform/platform_internal.h"
#ifndef _WIN32
#include <pthread.h>
#include <strings.h>
#endif
#include "examples/graphics/gallery_arrows.h"
#include "examples/graphics/gltf_remote.h"
#include "tests/integration/visual_example.h"

#include <sulfur/animation.h>
#include <sulfur/graphics_scene.h>
#include <sulfur/input.h>
#include <sulfur/network.h>
#include <sulfur/ui.h>
#include <sulfur/window.h>

#include <inttypes.h>
#include <limits.h>
#include "input/input_codes.h"
#include <math.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum {
    BTN_PREVIOUS,
    BTN_NEXT,
    BTN_FORMAT,
    BTN_INSPECT,
    BTN_REFRESH,
    BTN_SCENE,
    BTN_CAMERA,
    BTN_ANIM,
    BTN_PLAY,
    BTN_VARIANT,
    BTN_ENV,
    BTN_LIGHT,
    BTN_TONE,
    BUTTON_COUNT,
};

enum {
    PANE_NAVIGATION,
    PANE_NAV_TITLE,
    PANE_CONTROLS,
    PANE_INFORMATION,
    PANE_FEATURE,
    PANE_FILENAME,
    PANE_VIEWPOINT,
    PANE_VIEWPORT,
    PANE_FOOTER,
    LAYOUT_PANES,
};

typedef enum env_preset {
    ENV_STUDIO,
    ENV_DAYLIGHT,
    ENV_SUNSET,
    ENV_UNIFORM,
    ENV_OFF,
    ENV_PRESET_COUNT,
} env_preset;

typedef enum light_mode {
    LIGHT_AUTO,
    LIGHT_STUDIO_PLUS_SCENE,
    LIGHT_SCENE_ONLY,
    LIGHT_UNLIT,
    LIGHT_MODE_COUNT,
} light_mode;

typedef struct geometry_summary {
    uint64_t vertices;
    uint64_t indices;
    uint64_t triangles;
    uint64_t lines;
    uint64_t points;
    uint32_t sections;
    uint32_t skinned_meshes;
    uint32_t skin_joints;
    uint32_t morphed_meshes;
    uint32_t morph_targets;
    uint32_t animation_tracks;
} geometry_summary;

typedef struct gltf_load_job {
    pthread_t thread;
    atomic_bool cancelled, done;
    bool fetch_catalog;
    bool bypass_cache;
    bool direct_mode;
    char catalog_url[512];
    char direct_location[512];
    char model_query[128];
    char format_query[64];
    size_t selected_model;
    size_t selected_variant;
    size_t scene_selection;
    gltf_catalog fetched_catalog;
    bool catalog_updated;
    char catalog_diagnostic[256];
    gltf_remote_scene remote;
    sulfur_status status;
} gltf_load_job;

typedef struct gallery {
    sulfur_window *window;
    sulfur_ui_context *ui;
    sulfur_input_context *input;
    sulfur_event_loop *loop;
    sulfur_graphics_context *graphics;
    sulfur_graphics_font *font;
    sulfur_graphics_target *scene_target;
    sulfur_pane *scene_pane, *layout[LAYOUT_PANES];
    sulfur_layout_rect bounds[LAYOUT_PANES];
    sulfur_window_rect scene_bounds;
    sulfur_ui_button *buttons[BUTTON_COUNT];
    sulfur_visual *arrows[2];
    sulfur_graphics_environment *environments[ENV_OFF];
    sulfur_environment_source prepared_source;

    gltf_catalog catalog;
    char catalog_url[512];
    char direct_location[512];
    char preferred_format[64];
    char initial_model_query[128];
    bool direct_mode;
    bool catalog_loaded;
    bool catalog_fetch_attempted;
    char catalog_note[256];

    gltf_load_job *load;
    gltf_load_job *shown_load;
    gltf_remote_scene *shown_remote;
    sulfur_scene_document *scene_document;
    sulfur_scene_document_runtime *document_runtime;
    sulfur_scene_instance *instance;
    sulfur_graphics_scene_renderer *renderer;

    uint32_t camera_count;
    uint32_t authored_camera_count;
    uint32_t camera_index;
    sulfur_scene_navigation_mode navigation_mode;
    uint32_t movement, drag;
    double pointer_x, pointer_y, navigation_time;
    bool pointer_in_scene;

    uint32_t anim_clip;
    bool anim_rest;
    sulfur_animation_playback playback;
    double runtime_now;
    double anim_tick_time;

    uint32_t material_variant;

    env_preset env_preset;
    bool env_background;
    float env_yaw;
    float exposure_ev;
    sulfur_graphics_tone_map tone_map;
    light_mode light_mode;
    bool shadows;

    geometry_summary geom;
    sulfur_scene_stats scene_stats;
    sulfur_graphics_scene_stats gfx_stats;
    size_t mesh_draw_calls;

    size_t selected_model;
    size_t selected_variant;
    size_t scene_selection;
    size_t active_scene;
    size_t shown_model;
    size_t shown_variant;
    size_t scroll, last_scroll;

    bool redraw, load_pending, load_pending_refresh, scene_current, scene_dirty, inspect, error, render_blocked;
    uint32_t mesh_upload_budget;
    char render_issue[256];
    char status[384];
    uint64_t window_id;
} gallery;

static const sulfur_graphics_color
    color_background = {.047f, .067f, .098f, 1.f},
    color_panel = {.074f, .106f, .15f, 1.f},
    color_divider = {.15f, .22f, .30f, 1.f},
    color_bright = {.93f, .96f, 1.f, 1.f},
    color_muted = {.65f, .74f, .84f, 1.f},
    color_accent = {.41f, .82f, .80f, 1.f},
    color_warning = {1.f, .73f, .48f, 1.f};

static const char *env_preset_name(env_preset preset)
{
    static const char *const names[ENV_PRESET_COUNT] = {
        [ENV_STUDIO] = "Studio",
        [ENV_DAYLIGHT] = "Daylight",
        [ENV_SUNSET] = "Sunset",
        [ENV_UNIFORM] = "Uniform",
        [ENV_OFF] = "Off",
    };
    return (unsigned)preset < ENV_PRESET_COUNT ? names[preset] : "Studio";
}

static const char *light_mode_name(light_mode mode)
{
    static const char *const names[LIGHT_MODE_COUNT] = {
        [LIGHT_AUTO] = "Auto",
        [LIGHT_STUDIO_PLUS_SCENE] = "Rig+Scene",
        [LIGHT_SCENE_ONLY] = "Scene",
        [LIGHT_UNLIT] = "Unlit",
    };
    return (unsigned)mode < LIGHT_MODE_COUNT ? names[mode] : "Auto";
}

static const char *tone_map_name(sulfur_graphics_tone_map tone)
{
    switch (tone) {
    case SULFUR_GRAPHICS_TONE_MAP_ACES: return "ACES";
    case SULFUR_GRAPHICS_TONE_MAP_REINHARD: return "Reinhard";
    case SULFUR_GRAPHICS_TONE_MAP_NONE: return "None";
    default: return "ACES";
    }
}

static const char *nav_mode_name(sulfur_scene_navigation_mode mode)
{
    switch (mode) {
    case SULFUR_SCENE_NAV_EXAMINE: return "Examine";
    case SULFUR_SCENE_NAV_WALK: return "Walk";
    case SULFUR_SCENE_NAV_FLY: return "Fly";
    case SULFUR_SCENE_NAV_LOOKAT: return "LookAt";
    default: return "None";
    }
}

static const char *diagnostic_kind_name(sulfur_scene_document_diagnostic_kind kind)
{
    switch (kind) {
    case SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_IDENTIFICATION: return "Format identification";
    case SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_RESOURCE: return "Resource retrieval";
    case SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_SYNTAX: return "glTF / GLB syntax";
    case SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_STRUCTURE: return "glTF structure";
    case SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_LIMIT: return "Resource limit";
    case SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_UNSUPPORTED: return "Unsupported extension or feature";
    case SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_CONVERSION: return "Scene conversion";
    case SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_SCRIPT: return "Script";
    case SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_RUNTIME: return "Runtime";
    default: return "glTF";
    }
}

static double monotonic_now(void)
{
    struct timespec now;
    return sulfur_monotonic_time(&now) == 0 ? (double)now.tv_sec + (double)now.tv_nsec * 1e-9 : 0.0;
}

static float viewport_aspect(const gallery *state)
{
    return state->scene_bounds.width > 0U && state->scene_bounds.height > 0U ?
        (float)state->scene_bounds.width / (float)state->scene_bounds.height : 1.5f;
}

static void note(gallery *state, bool error, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(state->status, sizeof(state->status), format, args);
    va_end(args);
    state->error = error;
    state->redraw = true;
}

static void format_bytes(uint64_t bytes, char *out, size_t capacity)
{
    if (bytes >= (UINT64_C(1) << 20)) {
        snprintf(out, capacity, "%.2f MiB", (double)bytes / (double)(1U << 20));
    } else if (bytes >= (UINT64_C(1) << 10)) {
        snprintf(out, capacity, "%.1f KiB", (double)bytes / 1024.0);
    } else {
        snprintf(out, capacity, "%" PRIu64 " B", bytes);
    }
}

static void format_count(uint64_t count, char *out, size_t capacity)
{
    if (count >= 1000000U) {
        snprintf(out, capacity, "%.2fM", (double)count / 1e6);
    } else if (count >= 1000U) {
        snprintf(out, capacity, "%.1fk", (double)count / 1e3);
    } else {
        snprintf(out, capacity, "%" PRIu64, count);
    }
}

static sulfur_status create_environments(gallery *state)
{
    state->prepared_source = (sulfur_environment_source){.type = SULFUR_ENVIRONMENT_PREPARED};
    const sulfur_graphics_environment_source sources[ENV_OFF] = {
        [ENV_STUDIO] = {
            .type = SULFUR_GRAPHICS_ENVIRONMENT_PROCEDURAL,
            .color = {.85f, .90f, .98f},
            .ground = {.28f, .30f, .34f},
            .sun_color = {4.5f, 4.3f, 4.0f},
            .sun_direction = {.45f, .78f, .43f},
            .sun_exponent = 48.f,
        },
        [ENV_DAYLIGHT] = {
            .type = SULFUR_GRAPHICS_ENVIRONMENT_PROCEDURAL,
            .color = {.36f, .72f, 1.35f},
            .ground = {.24f, .20f, .16f},
            .sun_color = {10.f, 9.2f, 7.6f},
            .sun_direction = {.55f, .70f, .45f},
            .sun_exponent = 220.f,
        },
        [ENV_SUNSET] = {
            .type = SULFUR_GRAPHICS_ENVIRONMENT_PROCEDURAL,
            .color = {.32f, .28f, .58f},
            .ground = {.20f, .10f, .06f},
            .sun_color = {12.f, 5.2f, 2.0f},
            .sun_direction = {.75f, .24f, .62f},
            .sun_exponent = 160.f,
        },
        [ENV_UNIFORM] = {
            .type = SULFUR_GRAPHICS_ENVIRONMENT_UNIFORM,
            .color = {.82f, .86f, .92f},
        },
    };
    const sulfur_graphics_environment_quality quality = {
        .face_size = 64U,
        .diffuse_size = 16U,
        .diffuse_samples = 64U,
        .specular_samples = 64U,
    };
    for (unsigned i = 0; i < ENV_OFF; ++i) {
        const sulfur_status status = sulfur_graphics_environment_create(state->graphics, &sources[i], &quality,
            &state->environments[i]);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static void destroy_environments(gallery *state)
{
    for (unsigned i = 0; i < ENV_OFF; ++i) {
        if (state->environments[i] != NULL) {
            (void)sulfur_graphics_environment_destroy(state->environments[i]);
            state->environments[i] = NULL;
        }
    }
}

static bool photometric_light_unit(sulfur_light_intensity_unit unit)
{
    return unit == SULFUR_LIGHT_INTENSITY_RADIANCE || unit == SULFUR_LIGHT_INTENSITY_RADIANT ||
        unit == SULFUR_LIGHT_INTENSITY_IRRADIANCE || unit == SULFUR_LIGHT_INTENSITY_CANDELA ||
        unit == SULFUR_LIGHT_INTENSITY_LUX || unit == SULFUR_LIGHT_INTENSITY_WATT ||
        unit == SULFUR_LIGHT_INTENSITY_LUMEN;
}

static void apply_scene_view_defaults(gallery *state)
{
    state->env_preset = ENV_STUDIO;
    state->env_background = true;
    state->exposure_ev = 0.0f;
    const sulfur_scene_asset *asset = state->instance != NULL ?
        sulfur_scene_instance_get_asset(state->instance) : NULL;
    if (asset == NULL) {
        return;
    }
    float directional = 0.f;
    float punctual = 0.f;
    bool photometric = false;
    for (uint32_t i = 0; i < asset->light_count; ++i) {
        const sulfur_scene_light *light = &asset->lights[i];
        if (!light->enabled || !photometric_light_unit(light->profile.intensity_unit) ||
            !isfinite(light->intensity) || light->intensity <= 0.f) {
            continue;
        }
        photometric = true;
        if (light->type == SULFUR_LIGHT_DIRECTIONAL) {
            directional = fmaxf(directional, light->intensity);
        } else if (light->type == SULFUR_LIGHT_POINT || light->type == SULFUR_LIGHT_SPOT) {
            punctual = fmaxf(punctual, light->intensity);
        }
    }
    if (!photometric) {
        return;
    }
    state->env_preset = ENV_OFF;
    state->env_background = false;
    const float key = directional > 0.f ? directional : punctual;
    if (key > 0.f) {
        state->exposure_ev = fminf(8.0f, fmaxf(-16.0f, log2f(3.14159265f / key)));
    }
}

static sulfur_status apply_environment(gallery *state)
{
    if (state->instance == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_scene_environment env = sulfur_scene_environment_default(&state->prepared_source);
    env.enabled = state->env_preset != ENV_OFF && state->environments[state->env_preset] != NULL;
    env.exposure_ev = state->exposure_ev;
    env.settings.intensity = 1.0f;
    env.settings.diffuse_intensity = 1.0f;
    env.settings.specular_intensity = 1.0f;
    env.settings.background_visible = state->env_background;
    env.settings.background_intensity = 0.85f;
    env.settings.background_roughness = 0.22f;
    const float c = cosf(state->env_yaw);
    const float s = sinf(state->env_yaw);
    env.settings.orientation = (sulfur_mat3f){{c, 0.f, -s, 0.f, 1.f, 0.f, s, 0.f, c}};
    const sulfur_status status = sulfur_scene_instance_set_environment(state->instance, &env);
    if (status == SULFUR_STATUS_SUCCESS) {
        state->scene_dirty = true;
        state->redraw = true;
    }
    return status;
}

static geometry_summary compute_geometry_summary(const sulfur_scene_asset *asset)
{
    geometry_summary summary = {0};
    if (asset == NULL) {
        return summary;
    }
    for (uint32_t i = 0; i < asset->mesh_count; ++i) {
        const sulfur_scene_mesh *mesh = &asset->meshes[i];
        summary.vertices += mesh->geometry.vertex_count;
        summary.indices += mesh->geometry.index_count;
        summary.sections += mesh->geometry.section_count;
        for (uint32_t s = 0; s < mesh->geometry.section_count; ++s) {
            const sulfur_mesh_section *sec = &mesh->geometry.sections[s];
            const uint32_t count = sec->index_count != 0U ? sec->index_count : mesh->geometry.vertex_count;
            switch (sec->topology) {
            case SULFUR_MESH_TRIANGLES: summary.triangles += count / 3U; break;
            case SULFUR_MESH_LINES: summary.lines += count / 2U; break;
            case SULFUR_MESH_POINTS: summary.points += count; break;
            }
        }
        if (mesh->skin != NULL) {
            ++summary.skinned_meshes;
            summary.skin_joints += mesh->skin->joint_count;
        }
        if (mesh->morph_count != 0U) {
            ++summary.morphed_meshes;
            summary.morph_targets += mesh->morph_count;
        }
    }
    for (uint32_t i = 0; i < asset->clip_count; ++i) {
        summary.animation_tracks += asset->clips[i].track_count;
    }
    return summary;
}

static uint32_t count_camera_occurrences(const sulfur_scene_asset *asset)
{
    if (asset == NULL) {
        return 0U;
    }
    uint32_t count = 0U;
    for (uint32_t i = 0; i < asset->node_count; ++i) {
        if (asset->nodes[i].camera != UINT32_MAX && sulfur_scene_occurrence_exists(asset, i)) {
            ++count;
        }
    }
    return count;
}

static const char *active_camera_name(const gallery *state, bool *orthographic)
{
    if (orthographic != NULL) {
        *orthographic = false;
    }
    if (state->instance == NULL) {
        return "None";
    }
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(state->instance);
    const uint32_t occ = sulfur_scene_instance_binding(state->instance, SULFUR_SCENE_BIND_VIEWPOINT).occurrence;
    if (occ < asset->node_count && asset->nodes[occ].camera < asset->camera_count) {
        const sulfur_scene_camera *cam = &asset->cameras[asset->nodes[occ].camera];
        if (orthographic != NULL) {
            *orthographic = cam->orthographic;
        }
        return cam->name != NULL && cam->name[0] != '\0' ? cam->name : "Camera";
    }
    return "Default";
}

static void update_button_labels(gallery *state)
{
    if (state->ui == NULL) {
        return;
    }
    char text[64];
    if (!state->direct_mode && state->selected_model < state->catalog.count) {
        const gltf_catalog_entry *entry = &state->catalog.entries[state->selected_model];
        const size_t vi = state->selected_variant < entry->variant_count ? state->selected_variant : 0U;
        snprintf(text, sizeof(text), "%s", entry->variant_count != 0U ? entry->variants[vi].kind : "glTF");
        (void)sulfur_ui_button_set_text(state->buttons[BTN_FORMAT], text);
        (void)sulfur_ui_button_set_enabled(state->buttons[BTN_FORMAT], entry->variant_count > 1U);
    } else {
        (void)sulfur_ui_button_set_text(state->buttons[BTN_FORMAT], "Direct");
        (void)sulfur_ui_button_set_enabled(state->buttons[BTN_FORMAT], false);
    }

    (void)sulfur_ui_button_set_text(state->buttons[BTN_INSPECT], state->inspect ? "3D View" : "Inspect");

    const size_t scene_count = state->shown_remote != NULL && state->shown_remote->metadata.scene_count != 0U ?
        state->shown_remote->metadata.scene_count : 1U;
    snprintf(text, sizeof(text), "Scene %zu/%zu", state->active_scene + 1U, scene_count);
    (void)sulfur_ui_button_set_text(state->buttons[BTN_SCENE], text);
    (void)sulfur_ui_button_set_enabled(state->buttons[BTN_SCENE], state->scene_current && scene_count > 1U);

    snprintf(text, sizeof(text), "Cam %u/%u", state->camera_count != 0U ? state->camera_index + 1U : 0U,
        state->camera_count);
    (void)sulfur_ui_button_set_text(state->buttons[BTN_CAMERA], text);
    (void)sulfur_ui_button_set_enabled(state->buttons[BTN_CAMERA], state->scene_current && state->camera_count > 1U);

    const sulfur_scene_asset *asset = state->instance != NULL ? sulfur_scene_instance_get_asset(state->instance) : NULL;
    const uint32_t clips = asset != NULL ? asset->clip_count : 0U;
    if (clips == 0U) {
        snprintf(text, sizeof(text), "No Anim");
    } else if (state->anim_rest) {
        snprintf(text, sizeof(text), "Anim: Rest");
    } else {
        snprintf(text, sizeof(text), "Anim %u/%u", state->anim_clip + 1U, clips);
    }
    (void)sulfur_ui_button_set_text(state->buttons[BTN_ANIM], text);
    (void)sulfur_ui_button_set_enabled(state->buttons[BTN_ANIM], state->scene_current && clips > 0U);

    (void)sulfur_ui_button_set_text(state->buttons[BTN_PLAY],
        (clips == 0U || state->anim_rest || state->playback.paused) ? "Play" : "Pause");
    (void)sulfur_ui_button_set_enabled(state->buttons[BTN_PLAY], state->scene_current && clips > 0U);

    const uint32_t variants = asset != NULL ? asset->material_variant_count : 0U;
    if (variants == 0U) {
        snprintf(text, sizeof(text), "Var: None");
    } else if (state->material_variant == UINT32_MAX || state->material_variant >= variants) {
        snprintf(text, sizeof(text), "Var: Default");
    } else {
        const char *vname = asset->material_variants[state->material_variant].name;
        snprintf(text, sizeof(text), "Var: %.11s", vname != NULL && vname[0] != '\0' ? vname : "Custom");
    }
    (void)sulfur_ui_button_set_text(state->buttons[BTN_VARIANT], text);
    (void)sulfur_ui_button_set_enabled(state->buttons[BTN_VARIANT], state->scene_current && variants > 0U);

    snprintf(text, sizeof(text), "Env: %s", env_preset_name(state->env_preset));
    (void)sulfur_ui_button_set_text(state->buttons[BTN_ENV], text);

    snprintf(text, sizeof(text), "Light: %s", light_mode_name(state->light_mode));
    (void)sulfur_ui_button_set_text(state->buttons[BTN_LIGHT], text);

    snprintf(text, sizeof(text), "Tone: %s", tone_map_name(state->tone_map));
    (void)sulfur_ui_button_set_text(state->buttons[BTN_TONE], text);
}

static sulfur_status release_scene(gallery *state)
{
    if (state->renderer != NULL) {
        if (state->scene_target != NULL) {
            const sulfur_status waited = sulfur_graphics_target_wait(state->scene_target);
            if (waited != SULFUR_STATUS_SUCCESS) {
                return waited;
            }
        }
        const sulfur_status destroyed = sulfur_graphics_scene_renderer_destroy(state->renderer);
        if (destroyed != SULFUR_STATUS_SUCCESS && destroyed != SULFUR_STATUS_DEVICE_LOST) {
            return destroyed;
        }
        state->renderer = NULL;
    }
    sulfur_scene_document_runtime_destroy(state->document_runtime);
    state->document_runtime = NULL;
    sulfur_scene_instance_destroy(state->instance);
    state->instance = NULL;
    state->scene_document = NULL;
    state->camera_count = 0U;
    state->authored_camera_count = 0U;
    state->camera_index = 0U;
    state->material_variant = UINT32_MAX;
    state->anim_clip = 0U;
    state->anim_rest = true;
    state->geom = (geometry_summary){0};
    state->scene_stats = (sulfur_scene_stats){0};
    state->gfx_stats = (sulfur_graphics_scene_stats){0};
    state->mesh_draw_calls = 0U;
    state->render_blocked = false;
    state->render_issue[0] = '\0';
    return SULFUR_STATUS_SUCCESS;
}

static bool activate_scene_document(gallery *state, gltf_remote_scene *remote, bool keep_load_owner)
{
    sulfur_scene_document *loaded = remote->document;
    sulfur_scene_instance *instance = NULL;
    sulfur_scene_document_runtime *runtime = NULL;
    sulfur_graphics_scene_renderer *renderer = NULL;
    bool graphics_failed = false;

    sulfur_scene_document_information info;
    sulfur_status status = sulfur_scene_document_get_information(loaded, &info);
    const sulfur_scene_asset *source_asset = sulfur_scene_document_get_scene(loaded);
    const uint32_t authored_cameras = count_camera_occurrences(source_asset);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_document_instance_create(loaded, &instance);
    }
    if (status == SULFUR_STATUS_SUCCESS && authored_cameras != 0U) {
        uint32_t default_cam = UINT32_MAX;
        status = sulfur_scene_instance_add_default_viewpoint(instance, &default_cam);
    }
    sulfur_scene_document_runtime_configuration rt_cfg;
    sulfur_scene_document_runtime_configuration_default(&rt_cfg);
    const double now = monotonic_now();
    rt_cfg.start_time = now;
    rt_cfg.event_loop = state->loop;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_document_runtime_create(loaded, instance, &rt_cfg, &runtime);
    }
    const sulfur_scene_asset *inst_asset = instance != NULL ? sulfur_scene_instance_get_asset(instance) : NULL;
    const uint32_t total_cameras = count_camera_occurrences(inst_asset);
    const uint32_t initial_cam = info.initial_viewpoint < total_cameras ? info.initial_viewpoint : 0U;
    if (status == SULFUR_STATUS_SUCCESS && total_cameras != 0U) {
        status = sulfur_scene_document_runtime_select_viewpoint(runtime, initial_cam, viewport_aspect(state), now);
    }
    if (status == SULFUR_STATUS_SUCCESS && source_asset != NULL && source_asset->clip_count != 0U) {
        const sulfur_animation_playback pb = {.speed = 1.0, .loop = true, .paused = false};
        status = sulfur_scene_document_runtime_play_animation(runtime, 0U, &pb);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_document_runtime_step(runtime, now, viewport_aspect(state));
    }
    if (status == SULFUR_STATUS_SUCCESS && inst_asset != NULL && inst_asset->mesh_count != 0U) {
        status = sulfur_graphics_scene_renderer_create(state->graphics, instance, &renderer);
        if (status == SULFUR_STATUS_SUCCESS && state->mesh_upload_budget != 0U) {
            status = sulfur_graphics_scene_renderer_set_mesh_upload_budget(renderer, state->mesh_upload_budget);
        }
        if (status == SULFUR_STATUS_SUCCESS && state->mesh_upload_budget == 0U) {
            status = sulfur_graphics_scene_renderer_prepare(renderer, SULFUR_DEFORMATION_AUTO);
        }
        graphics_failed = status != SULFUR_STATUS_SUCCESS;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = release_scene(state);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        if (renderer != NULL) {
            (void)sulfur_graphics_scene_renderer_destroy(renderer);
        }
        sulfur_scene_document_runtime_destroy(runtime);
        sulfur_scene_instance_destroy(instance);
        snprintf(state->render_issue, sizeof(state->render_issue), "%s · %s",
            graphics_failed ? "Vulkan renderer preparation failed" : "Scene instantiation failed",
            sulfur_status_string(status));
        fprintf(stderr, "glTF diagnostic [%s] %s · %s\n",
            graphics_failed ? "Vulkan" : "Scene", remote->effective_url, state->render_issue);
        note(state, true, "Failed · %s", state->render_issue);
        return false;
    }

    (void)keep_load_owner;
    state->shown_remote = remote;
    state->scene_document = loaded;
    state->document_runtime = runtime;
    state->instance = instance;
    state->renderer = renderer;
    state->camera_count = total_cameras;
    state->authored_camera_count = authored_cameras;
    state->camera_index = initial_cam;
    state->navigation_mode = SULFUR_SCENE_NAV_EXAMINE;
    state->movement = state->drag = 0U;
    state->runtime_now = now;
    state->anim_tick_time = now;
    state->material_variant = UINT32_MAX;
    state->anim_clip = 0U;
    state->anim_rest = source_asset == NULL || source_asset->clip_count == 0U;
    state->playback = (sulfur_animation_playback){.speed = 1.0, .loop = true, .paused = false};
    if (!state->anim_rest) {
        float weight = 0.f;
        (void)sulfur_scene_document_runtime_get_animation(runtime, 0U, &state->playback, &weight);
    }
    if (remote->scene_selection != 0U) {
        state->active_scene = remote->scene_selection - 1U;
    } else if (remote->metadata.default_scene < remote->metadata.scene_count) {
        state->active_scene = remote->metadata.default_scene;
    } else {
        state->active_scene = 0U;
    }
    state->geom = compute_geometry_summary(source_asset);
    (void)sulfur_scene_instance_get_stats(instance, &state->scene_stats);
    if (renderer != NULL) {
        (void)sulfur_graphics_scene_renderer_get_stats(renderer, &state->gfx_stats);
        (void)sulfur_graphics_scene_renderer_get_mesh_draw_calls(renderer, &state->mesh_draw_calls);
    }
    apply_scene_view_defaults(state);
    (void)apply_environment(state);
    state->scene_current = true;
    state->scene_dirty = true;
    state->redraw = true;
    state->render_blocked = false;
    state->render_issue[0] = '\0';
    state->scroll = 0U;
    state->last_scroll = 0U;
    state->shown_model = state->selected_model;
    state->shown_variant = state->selected_variant;
    update_button_labels(state);

    char tris[32], xfer[32];
    format_count(state->geom.triangles, tris, sizeof(tris));
    format_bytes(remote->total_downloaded_bytes, xfer, sizeof(xfer));
    const char *milestone = renderer == NULL ? "Parsed only (no meshes)" :
        remote->metadata.unsupported_used_count != 0U ? "Rendered with optional extension notice" : "Rendered";
    note(state, false, "%s · %s · %s tris · %u meshes · %zu ext (%zu unsupported) · %s in %.0f ms",
        milestone, remote->label != NULL ? remote->label : "glTF", tris,
        source_asset != NULL ? source_asset->mesh_count : 0U,
        remote->metadata.extensions_used_count, remote->metadata.unsupported_used_count, xfer, remote->load_ms);

    const char *title = state->direct_mode ? state->direct_location :
        (state->shown_model < state->catalog.count ? state->catalog.entries[state->shown_model].label : "Model");
    printf("glTF %zu/%zu %s: %s, glTF %s, %s, %u meshes, %" PRIu64 " tris, %u anims, %u variants, %zu/%zu ext supported, %zu external fetches (%s, %.0f ms)\n",
        state->direct_mode ? 1U : state->shown_model + 1U,
        state->direct_mode ? 1U : state->catalog.count,
        title, remote->label != NULL ? remote->label : "glTF",
        remote->metadata.version[0] != '\0' ? remote->metadata.version : "2.0",
        milestone, source_asset != NULL ? source_asset->mesh_count : 0U, state->geom.triangles,
        source_asset != NULL ? source_asset->clip_count : 0U,
        source_asset != NULL ? source_asset->material_variant_count : 0U,
        remote->metadata.supported_used_count, remote->metadata.extensions_used_count,
        remote->external_requests, xfer, remote->load_ms);
    fflush(stdout);
    return true;
}

static bool job_cancelled(void *user)
{
    const gltf_load_job *job = user;
    return atomic_load_explicit(&job->cancelled, memory_order_relaxed);
}

static void *load_worker(void *user)
{
    gltf_load_job *job = user;
    char target_url[512] = "";
    if (job->direct_mode) {
        snprintf(target_url, sizeof(target_url), "%s", job->direct_location);
    } else {
        if (job->fetch_catalog) {
            const sulfur_status cat_status = gltf_catalog_fetch(&job->remote.http, job->catalog_url,
                job_cancelled, job, &job->fetched_catalog, job->catalog_diagnostic);
            if (cat_status == SULFUR_STATUS_SUCCESS && job->fetched_catalog.count != 0U) {
                job->catalog_updated = true;
                if (job->model_query[0] != '\0') {
                    const size_t found = gltf_catalog_find_model(&job->fetched_catalog, job->model_query);
                    if (found != SIZE_MAX) {
                        job->selected_model = found;
                    }
                }
                if (job->selected_model >= job->fetched_catalog.count) {
                    job->selected_model = 0U;
                }
                if (job->format_query[0] != '\0') {
                    job->selected_variant = gltf_catalog_find_variant(
                        &job->fetched_catalog.entries[job->selected_model], job->format_query);
                } else if (job->selected_variant >= job->fetched_catalog.entries[job->selected_model].variant_count) {
                    job->selected_variant = 0U;
                }
                (void)gltf_catalog_model_url(&job->fetched_catalog, job->selected_model, job->selected_variant,
                    target_url, sizeof(target_url));
            }
        }
        if (target_url[0] == '\0') {
            snprintf(target_url, sizeof(target_url), "%s", job->direct_location);
        }
    }
    if (job_cancelled(job)) {
        job->status = SULFUR_STATUS_RESOURCE_BUSY;
    } else if (target_url[0] == '\0') {
        job->status = SULFUR_STATUS_INVALID_ARGUMENT;
        snprintf(job->remote.diagnostic.reason, sizeof(job->remote.diagnostic.reason),
            "No valid model URL in catalog");
    } else {
        job->status = gltf_remote_open(&job->remote, target_url, job->scene_selection);
    }
    atomic_store_explicit(&job->done, true, memory_order_release);
    return NULL;
}

static void start_model_load(gallery *state, bool fetch_catalog, bool bypass_cache)
{
    state->load_pending = false;
    state->load_pending_refresh = false;
    gltf_load_job *job = calloc(1U, sizeof(*job));
    if (job == NULL) {
        note(state, true, "Could not allocate model load job");
        return;
    }
    gltf_remote_http_config(&job->remote.http);
    job->remote.http.no_cache = bypass_cache;
    job->remote.cancelled = job_cancelled;
    job->remote.cancel_user = job;
    job->fetch_catalog = fetch_catalog && !state->direct_mode;
    job->bypass_cache = bypass_cache;
    job->direct_mode = state->direct_mode;
    job->selected_model = state->selected_model;
    job->selected_variant = state->selected_variant;
    job->scene_selection = state->scene_selection;
    snprintf(job->catalog_url, sizeof(job->catalog_url), "%s",
        state->catalog_url[0] != '\0' ? state->catalog_url : GLTF_SAMPLE_ASSETS_INDEX_URL);
    snprintf(job->model_query, sizeof(job->model_query), "%s", state->initial_model_query);
    snprintf(job->format_query, sizeof(job->format_query), "%s", state->preferred_format);
    if (state->direct_mode) {
        snprintf(job->direct_location, sizeof(job->direct_location), "%s", state->direct_location);
    } else if (state->selected_model < state->catalog.count) {
        (void)gltf_catalog_model_url(&state->catalog, state->selected_model, state->selected_variant,
            job->direct_location, sizeof(job->direct_location));
    }
    atomic_init(&job->done, false);
    atomic_init(&job->cancelled, false);
    if (pthread_create(&job->thread, NULL, load_worker, job) != 0) {
        free(job);
        note(state, true, "Could not start background loader thread");
        return;
    }
    state->load = job;
}

static void select_model(gallery *state, size_t model, size_t variant, size_t scene_selection, bool refresh)
{
    state->scene_current = false;
    state->movement = state->drag = 0U;
    state->pointer_in_scene = false;
    state->selected_model = model;
    state->selected_variant = variant;
    state->scene_selection = scene_selection;
    state->active_scene = scene_selection != 0U ? scene_selection - 1U : 0U;
    state->inspect = false;
    const bool need_catalog = !state->direct_mode && (!state->catalog_fetch_attempted || refresh);
    if (need_catalog) {
        state->catalog_fetch_attempted = true;
    }
    note(state, false, need_catalog ? "Fetching Khronos catalog and model…" :
        "Loading glTF/GLB and external resources…");
    update_button_labels(state);
    if (state->load != NULL) {
        atomic_store_explicit(&state->load->cancelled, true, memory_order_relaxed);
        state->load_pending = true;
        state->load_pending_refresh = refresh;
    } else {
        start_model_load(state, need_catalog, refresh);
    }
}

static void poll_model_load(gallery *state)
{
    gltf_load_job *job = state->load;
    if (job == NULL || !atomic_load_explicit(&job->done, memory_order_acquire)) {
        return;
    }
    (void)pthread_join(job->thread, NULL);
    state->load = NULL;
    if (job->catalog_updated) {
        gltf_catalog_destroy(&state->catalog);
        state->catalog = job->fetched_catalog;
        job->fetched_catalog = (gltf_catalog){0};
        state->catalog_loaded = true;
        state->selected_model = job->selected_model;
        state->selected_variant = job->selected_variant;
        state->initial_model_query[0] = '\0';
        snprintf(state->catalog_note, sizeof(state->catalog_note),
            "Khronos model-index.json (%zu models)", state->catalog.count);
    } else if (job->fetch_catalog) {
        gltf_catalog_destroy(&job->fetched_catalog);
        snprintf(state->catalog_note, sizeof(state->catalog_note),
            "Built-in Khronos catalog (%zu models · index unavailable: %s)",
            state->catalog.count, job->catalog_diagnostic[0] != '\0' ? job->catalog_diagnostic : "offline");
    }

    if (!atomic_load_explicit(&job->cancelled, memory_order_relaxed)) {
        if (job->status == SULFUR_STATUS_SUCCESS && job->remote.document != NULL) {
            if (activate_scene_document(state, &job->remote, true)) {
                if (state->shown_load != NULL) {
                    gltf_remote_close(&state->shown_load->remote);
                    free(state->shown_load);
                }
                state->shown_load = job;
                job = NULL;
            }
        } else {
            (void)release_scene(state);
            if (state->shown_load != NULL) {
                gltf_remote_close(&state->shown_load->remote);
                free(state->shown_load);
            }
            state->shown_load = job;
            state->shown_remote = &job->remote;
            state->shown_model = state->selected_model;
            state->shown_variant = state->selected_variant;
            state->scene_current = false;
            job = NULL;
            const sulfur_scene_document_diagnostic *diag = &state->shown_remote->diagnostic;
            const char *reason = diag->reason[0] != '\0' ? diag->reason :
                sulfur_status_string(state->shown_load->status);
            fprintf(stderr, "glTF load failed [%s] %s · %s%s%s\n",
                diagnostic_kind_name(diag->kind),
                diag->source[0] != '\0' ? diag->source : state->shown_remote->source_url,
                diag->subject[0] != '\0' ? diag->subject : "",
                diag->subject[0] != '\0' ? " · " : "", reason);
            note(state, true, "Failed · %s · %s", diagnostic_kind_name(diag->kind), reason);
            update_button_labels(state);
        }
    }
    if (job != NULL) {
        gltf_catalog_destroy(&job->fetched_catalog);
        gltf_remote_close(&job->remote);
        free(job);
    }
    if (state->load_pending) {
        start_model_load(state, state->load_pending_refresh, state->load_pending_refresh);
    }
}

static void switch_gltf_scene(gallery *state)
{
    if (!state->scene_current || state->shown_remote == NULL || state->shown_remote->metadata.scene_count <= 1U) {
        return;
    }
    const size_t next = (state->active_scene + 1U) % state->shown_remote->metadata.scene_count;
    gltf_remote_scene *remote = state->shown_remote;
    sulfur_scene_document *previous_document = remote->document;
    const size_t previous_selection = remote->scene_selection;
    const char *previous_label = remote->label;
    remote->document = NULL;
    const sulfur_status status = gltf_remote_reopen_scene(remote, next + 1U);
    if (status == SULFUR_STATUS_SUCCESS && activate_scene_document(state, remote, true)) {
        sulfur_scene_document_destroy(previous_document);
        state->scene_selection = next + 1U;
    } else {
        sulfur_scene_document_destroy(remote->document);
        remote->document = previous_document;
        remote->scene_selection = previous_selection;
        remote->label = previous_label;
        if (status != SULFUR_STATUS_SUCCESS) {
            const char *reason = remote->diagnostic.reason[0] != '\0' ?
                remote->diagnostic.reason : sulfur_status_string(status);
            note(state, true, "Scene %zu switch failed · %s", next + 1U, reason);
        }
    }
}

static void cycle_camera(gallery *state)
{
    if (!state->scene_current || state->document_runtime == NULL || state->camera_count <= 1U) {
        return;
    }
    const uint32_t next = (state->camera_index + 1U) % state->camera_count;
    const sulfur_status status = sulfur_scene_document_runtime_select_viewpoint(state->document_runtime, next,
        viewport_aspect(state), state->runtime_now);
    if (status == SULFUR_STATUS_SUCCESS) {
        state->camera_index = next;
        state->movement = state->drag = 0U;
        state->scene_dirty = state->redraw = true;
        update_button_labels(state);
        bool ortho = false;
        const char *name = active_camera_name(state, &ortho);
        note(state, false, "Camera %u/%u · %s (%s)", next + 1U, state->camera_count, name,
            ortho ? "Orthographic" : "Perspective");
    } else {
        note(state, true, "Camera switch failed · %s", sulfur_status_string(status));
    }
}

static void cycle_animation(gallery *state)
{
    if (!state->scene_current || state->document_runtime == NULL || state->instance == NULL) {
        return;
    }
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(state->instance);
    if (asset->clip_count == 0U) {
        return;
    }
    if (!state->anim_rest && state->anim_clip + 1U < asset->clip_count) {
        ++state->anim_clip;
    } else if (!state->anim_rest) {
        state->anim_rest = true;
    } else {
        state->anim_rest = false;
        state->anim_clip = 0U;
    }
    if (state->anim_rest) {
        (void)sulfur_scene_document_runtime_play_animation(state->document_runtime, SULFUR_SCENE_DOCUMENT_NONE, NULL);
        sulfur_scene_instance_reset(state->instance);
        (void)sulfur_scene_instance_set_material_variant(state->instance, state->material_variant);
        (void)apply_environment(state);
        (void)sulfur_scene_document_runtime_select_viewpoint(state->document_runtime, state->camera_index,
            viewport_aspect(state), state->runtime_now);
        (void)sulfur_scene_document_runtime_step(state->document_runtime, state->runtime_now, viewport_aspect(state));
        note(state, false, "Animation · Rest pose");
    } else {
        const sulfur_animation_clip *clip = &asset->clips[state->anim_clip];
        state->playback.time = clip->start;
        state->playback.paused = false;
        (void)sulfur_scene_document_runtime_play_animation(state->document_runtime, state->anim_clip, &state->playback);
        (void)sulfur_scene_document_runtime_step(state->document_runtime, state->runtime_now, viewport_aspect(state));
        note(state, false, "Animation %u/%u · %s (%.2fs)", state->anim_clip + 1U, asset->clip_count,
            clip->name != NULL && clip->name[0] != '\0' ? clip->name : "Clip", clip->end - clip->start);
    }
    state->anim_tick_time = monotonic_now();
    state->scene_dirty = state->redraw = true;
    update_button_labels(state);
}

static void toggle_playback(gallery *state)
{
    if (!state->scene_current || state->document_runtime == NULL || state->instance == NULL) {
        return;
    }
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(state->instance);
    if (asset->clip_count == 0U) {
        return;
    }
    if (state->anim_rest) {
        state->anim_rest = false;
        state->playback.paused = false;
        state->playback.time = asset->clips[state->anim_clip].start;
    } else {
        state->playback.paused = !state->playback.paused;
    }
    (void)sulfur_scene_document_runtime_play_animation(state->document_runtime, state->anim_clip, &state->playback);
    state->anim_tick_time = monotonic_now();
    state->scene_dirty = state->redraw = true;
    update_button_labels(state);
}

static void seek_or_speed_animation(gallery *state, double time_delta, double speed_delta, bool toggle_loop)
{
    if (!state->scene_current || state->document_runtime == NULL || state->instance == NULL) {
        return;
    }
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(state->instance);
    if (asset->clip_count == 0U) {
        return;
    }
    if (state->anim_rest) {
        state->anim_rest = false;
    }
    const sulfur_animation_clip *clip = &asset->clips[state->anim_clip];
    if (time_delta != 0.0) {
        state->playback.time = fmax(clip->start, fmin(clip->end, state->playback.time + time_delta));
    }
    if (speed_delta != 0.0) {
        state->playback.speed = fmax(-4.0, fmin(4.0, state->playback.speed + speed_delta));
    }
    if (toggle_loop) {
        state->playback.loop = !state->playback.loop;
    }
    (void)sulfur_scene_document_runtime_play_animation(state->document_runtime, state->anim_clip, &state->playback);
    (void)sulfur_scene_document_runtime_step(state->document_runtime, state->runtime_now, viewport_aspect(state));
    state->anim_tick_time = monotonic_now();
    state->scene_dirty = state->redraw = true;
    update_button_labels(state);
    note(state, false, "Animation · %.2fs / %.2fs · %+.2f× · %s",
        state->playback.time - clip->start, clip->end - clip->start,
        state->playback.speed, state->playback.loop ? "Loop" : "Once");
}

static void cycle_material_variant(gallery *state)
{
    if (!state->scene_current || state->instance == NULL) {
        return;
    }
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(state->instance);
    if (asset->material_variant_count == 0U) {
        note(state, false, "Model has no KHR_materials_variants");
        return;
    }
    if (state->material_variant == UINT32_MAX) {
        state->material_variant = 0U;
    } else if (state->material_variant + 1U < asset->material_variant_count) {
        ++state->material_variant;
    } else {
        state->material_variant = UINT32_MAX;
    }
    const sulfur_status status = sulfur_scene_instance_set_material_variant(state->instance, state->material_variant);
    if (status == SULFUR_STATUS_SUCCESS) {
        (void)sulfur_scene_instance_update(state->instance);
        state->scene_dirty = state->redraw = true;
        update_button_labels(state);
        if (state->material_variant == UINT32_MAX) {
            note(state, false, "Material variant · Default");
        } else {
            const char *name = asset->material_variants[state->material_variant].name;
            note(state, false, "Material variant %u/%u · %s", state->material_variant + 1U,
                asset->material_variant_count, name != NULL && name[0] != '\0' ? name : "Variant");
        }
    } else {
        note(state, true, "Material variant failed · %s", sulfur_status_string(status));
    }
}

static void cycle_format_variant(gallery *state)
{
    if (state->direct_mode || state->selected_model >= state->catalog.count) {
        return;
    }
    const gltf_catalog_entry *entry = &state->catalog.entries[state->selected_model];
    if (entry->variant_count <= 1U) {
        return;
    }
    const size_t next = (state->selected_variant + 1U) % entry->variant_count;
    select_model(state, state->selected_model, next, 0U, false);
}

static sulfur_scene_viewport scene_viewport(const gallery *state)
{
    const sulfur_window_rect b = state->scene_bounds;
    return (sulfur_scene_viewport){b.x, b.y, b.width, b.height};
}

static bool viewport_contains(const gallery *state, double x, double y)
{
    const sulfur_window_rect b = state->scene_bounds;
    return x >= b.x && y >= b.y && x - b.x < b.width && y - b.y < b.height;
}

static sulfur_status navigate(gallery *state, sulfur_scene_navigation_motion motion, bool focus, bool restore, bool fit_all)
{
    if (state->instance == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    const float aspect = viewport_aspect(state);
    const uint32_t occ = sulfur_scene_instance_binding(state->instance, SULFUR_SCENE_BIND_VIEWPOINT).occurrence;
    if (occ == UINT32_MAX) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (restore) {
        status = sulfur_scene_instance_set_camera_pose(state->instance, occ, aspect, NULL);
    }
    sulfur_scene_camera_pose pose;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_camera_pose(state->instance, occ, aspect, &pose);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (fit_all) {
        sulfur_aabbd bounds;
        bool found = false;
        status = sulfur_scene_instance_visible_bounds(state->instance, &bounds, &found);
        if (status == SULFUR_STATUS_SUCCESS && found) {
            status = sulfur_scene_camera_frame(&pose, bounds, aspect);
        }
    } else if (focus) {
        sulfur_rayd ray;
        double dist;
        bool found = false;
        status = sulfur_scene_camera_pointer_ray(&pose, scene_viewport(state),
            (sulfur_vec2d){state->pointer_x, state->pointer_y}, &ray, &dist);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_camera_focus(state->instance, &pose, ray, aspect, &found);
        }
        if (status == SULFUR_STATUS_SUCCESS && !found) {
            return status;
        }
    } else if (!restore) {
        const sulfur_scene_navigation nav = sulfur_scene_instance_navigation(state->instance, occ);
        status = sulfur_scene_camera_navigate(state->instance, &pose, &nav, state->navigation_mode, motion);
    }
    if (status == SULFUR_STATUS_SUCCESS && (!restore || fit_all)) {
        status = sulfur_scene_instance_set_camera_pose(state->instance, occ, aspect, &pose);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        state->scene_dirty = true;
        state->redraw = true;
    }
    return status;
}

static bool animation_active(const gallery *state)
{
    if (!state->scene_current || state->anim_rest || state->playback.paused || state->instance == NULL) {
        return false;
    }
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(state->instance);
    return state->anim_clip < asset->clip_count &&
        asset->clips[state->anim_clip].end > asset->clips[state->anim_clip].start &&
        state->playback.speed != 0.0;
}

static sulfur_status tick_runtime(gallery *state)
{
    if (!state->scene_current || state->instance == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    const double now = monotonic_now();
    if (state->movement != 0U) {
        const double elapsed = fmin(0.1, fmax(0.0, now - state->navigation_time));
        state->navigation_time = now;
        if (elapsed > 0.0) {
            const uint32_t keys = state->movement;
            const sulfur_scene_navigation_motion motion = {
                .seconds = elapsed,
                .movement = {
                    (double)((keys >> 3) & 1U) - (double)((keys >> 1) & 1U),
                    (double)((keys >> 5) & 1U) - (double)((keys >> 4) & 1U),
                    (double)(keys & 1U) - (double)((keys >> 2) & 1U),
                },
            };
            const sulfur_status nav = navigate(state, motion, false, false, false);
            if (nav != SULFUR_STATUS_SUCCESS) {
                return nav;
            }
        }
    }
    if (animation_active(state) && state->document_runtime != NULL) {
        const double dt = fmin(0.1, fmax(0.0, now - state->anim_tick_time));
        state->anim_tick_time = now;
        if (dt > 0.0) {
            const uint64_t rev_before = sulfur_scene_instance_revision(state->instance);
            const uint64_t mat_before = sulfur_scene_instance_material_revision(state->instance);
            const uint64_t light_before = sulfur_scene_instance_lighting_revision(state->instance);
            state->runtime_now += dt;
            const sulfur_status status = sulfur_scene_document_runtime_step(state->document_runtime,
                state->runtime_now, viewport_aspect(state));
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            float weight = 0.f;
            (void)sulfur_scene_document_runtime_get_animation(state->document_runtime, state->anim_clip,
                &state->playback, &weight);
            if (rev_before != sulfur_scene_instance_revision(state->instance) ||
                mat_before != sulfur_scene_instance_material_revision(state->instance) ||
                light_before != sulfur_scene_instance_lighting_revision(state->instance)) {
                state->scene_dirty = true;
                state->redraw = true;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_event_flow on_ui_event(const void *payload, void *user)
{
    const sulfur_ui_event *event = payload;
    gallery *state = user;
    if (event->kind != SULFUR_UI_ACTIVATED) {
        return SULFUR_EVENT_CONTINUE;
    }
    for (size_t i = 0; i < BUTTON_COUNT; ++i) {
        if (event->control_id != sulfur_ui_control_id(sulfur_ui_button_control(state->buttons[i]))) {
            continue;
        }
        switch (i) {
        case BTN_PREVIOUS:
            if (!state->direct_mode && state->catalog.count != 0U) {
                const size_t next = (state->selected_model + state->catalog.count - 1U) % state->catalog.count;
                const size_t var = gltf_catalog_find_variant(&state->catalog.entries[next], state->preferred_format);
                select_model(state, next, var, 0U, false);
            }
            break;
        case BTN_NEXT:
            if (!state->direct_mode && state->catalog.count != 0U) {
                const size_t next = (state->selected_model + 1U) % state->catalog.count;
                const size_t var = gltf_catalog_find_variant(&state->catalog.entries[next], state->preferred_format);
                select_model(state, next, var, 0U, false);
            }
            break;
        case BTN_FORMAT:
            cycle_format_variant(state);
            break;
        case BTN_INSPECT:
            state->inspect = !state->inspect;
            state->movement = state->drag = 0U;
            state->redraw = true;
            update_button_labels(state);
            break;
        case BTN_REFRESH:
            select_model(state, state->selected_model, state->selected_variant, state->active_scene + 1U, true);
            break;
        case BTN_SCENE:
            switch_gltf_scene(state);
            break;
        case BTN_CAMERA:
            cycle_camera(state);
            break;
        case BTN_ANIM:
            cycle_animation(state);
            break;
        case BTN_PLAY:
            toggle_playback(state);
            break;
        case BTN_VARIANT:
            cycle_material_variant(state);
            break;
        case BTN_ENV:
            state->env_preset = (env_preset)((state->env_preset + 1U) % ENV_PRESET_COUNT);
            (void)apply_environment(state);
            update_button_labels(state);
            note(state, false, "Environment · %s · Sky %s · EV %+.2f",
                env_preset_name(state->env_preset), state->env_background ? "On" : "Off", state->exposure_ev);
            break;
        case BTN_LIGHT:
            state->light_mode = (light_mode)((state->light_mode + 1U) % LIGHT_MODE_COUNT);
            state->scene_dirty = state->redraw = true;
            update_button_labels(state);
            note(state, false, "Lighting · %s · Shadows %s",
                light_mode_name(state->light_mode), state->shadows ? "On" : "Off");
            break;
        case BTN_TONE:
            state->tone_map = state->tone_map == SULFUR_GRAPHICS_TONE_MAP_ACES ? SULFUR_GRAPHICS_TONE_MAP_REINHARD :
                state->tone_map == SULFUR_GRAPHICS_TONE_MAP_REINHARD ? SULFUR_GRAPHICS_TONE_MAP_NONE :
                SULFUR_GRAPHICS_TONE_MAP_ACES;
            state->scene_dirty = state->redraw = true;
            update_button_labels(state);
            note(state, false, "Tone mapping · %s · Exposure %+.2f EV",
                tone_map_name(state->tone_map), state->exposure_ev);
            break;
        default:
            break;
        }
        return SULFUR_EVENT_STOP;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow on_window_event(const void *payload, void *user)
{
    const sulfur_window_event *event = payload;
    gallery *state = user;
    if (event->window == state->window) {
        state->redraw = true;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow on_input_event(const void *payload, void *user)
{
    const sulfur_input_event *event = payload;
    gallery *state = user;
    if (event->window_id != state->window_id) {
        return SULFUR_EVENT_CONTINUE;
    }
    if (event->kind == SULFUR_INPUT_FOCUS_CHANGED && !event->focused) {
        state->movement = state->drag = 0U;
        state->pointer_in_scene = false;
        return SULFUR_EVENT_CONTINUE;
    }
    if (event->kind == SULFUR_INPUT_POINTER_LEFT) {
        state->drag = 0U;
        state->pointer_in_scene = false;
        return SULFUR_EVENT_CONTINUE;
    }

    const bool inspecting = state->inspect || state->renderer == NULL;
    if (event->kind == SULFUR_INPUT_KEY_PRESSED || event->kind == SULFUR_INPUT_KEY_REPEATED) {
        switch (event->control_index) {
        case KEY_F11:
            if (event->kind == SULFUR_INPUT_KEY_PRESSED) {
                sulfur_window_information effective, requested;
                sulfur_status status = sulfur_window_get_information(state->window, &effective);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_window_get_requested_information(state->window, &requested);
                }
                if (status == SULFUR_STATUS_SUCCESS) {
                    const bool pending = requested.fullscreen != effective.fullscreen;
                    status = sulfur_window_set_fullscreen(state->window,
                        !(pending ? requested.fullscreen : effective.fullscreen));
                }
                if (status != SULFUR_STATUS_SUCCESS) {
                    note(state, true, "Fullscreen failed · %s", sulfur_status_string(status));
                }
            }
            return SULFUR_EVENT_STOP;
        case KEY_MINUS:
            state->exposure_ev = fmaxf(-16.0f, state->exposure_ev - 0.25f);
            (void)apply_environment(state);
            note(state, false, "Exposure · %+.2f EV", state->exposure_ev);
            return SULFUR_EVENT_STOP;
        case KEY_EQUAL:
            state->exposure_ev = fminf(8.0f, state->exposure_ev + 0.25f);
            (void)apply_environment(state);
            note(state, false, "Exposure · %+.2f EV", state->exposure_ev);
            return SULFUR_EVENT_STOP;
        case KEY_H:
            state->env_yaw -= 0.26179939f;
            (void)apply_environment(state);
            note(state, false, "Environment rotation · %.0f°", fmodf(state->env_yaw * 57.29578f + 360.f, 360.f));
            return SULFUR_EVENT_STOP;
        case KEY_J:
            state->env_yaw += 0.26179939f;
            (void)apply_environment(state);
            note(state, false, "Environment rotation · %.0f°", fmodf(state->env_yaw * 57.29578f + 360.f, 360.f));
            return SULFUR_EVENT_STOP;
        case KEY_COMMA:
            seek_or_speed_animation(state, -0.1, 0.0, false);
            return SULFUR_EVENT_STOP;
        case KEY_DOT:
            seek_or_speed_animation(state, 0.1, 0.0, false);
            return SULFUR_EVENT_STOP;
        case KEY_LEFTBRACE:
            seek_or_speed_animation(state, 0.0, -0.25, false);
            return SULFUR_EVENT_STOP;
        case KEY_RIGHTBRACE:
            seek_or_speed_animation(state, 0.0, 0.25, false);
            return SULFUR_EVENT_STOP;
        default:
            break;
        }
    }

    if (event->kind == SULFUR_INPUT_KEY_PRESSED) {
        switch (event->control_index) {
        case KEY_I:
            state->inspect = !state->inspect;
            state->movement = state->drag = 0U;
            state->redraw = true;
            update_button_labels(state);
            return SULFUR_EVENT_STOP;
        case KEY_ESC:
            if (state->inspect) {
                state->inspect = false;
                state->redraw = true;
                update_button_labels(state);
                return SULFUR_EVENT_STOP;
            }
            break;
        case KEY_PAGEUP:
            if (!state->direct_mode && state->catalog.count != 0U) {
                const size_t next = (state->selected_model + state->catalog.count - 1U) % state->catalog.count;
                const size_t var = gltf_catalog_find_variant(&state->catalog.entries[next], state->preferred_format);
                select_model(state, next, var, 0U, false);
            }
            return SULFUR_EVENT_STOP;
        case KEY_PAGEDOWN:
            if (!state->direct_mode && state->catalog.count != 0U) {
                const size_t next = (state->selected_model + 1U) % state->catalog.count;
                const size_t var = gltf_catalog_find_variant(&state->catalog.entries[next], state->preferred_format);
                select_model(state, next, var, 0U, false);
            }
            return SULFUR_EVENT_STOP;
        case KEY_F5:
            select_model(state, state->selected_model, state->selected_variant, state->active_scene + 1U, true);
            return SULFUR_EVENT_STOP;
        case KEY_F:
            cycle_format_variant(state);
            return SULFUR_EVENT_STOP;
        case KEY_G:
            switch_gltf_scene(state);
            return SULFUR_EVENT_STOP;
        case KEY_V:
            cycle_camera(state);
            return SULFUR_EVENT_STOP;
        case KEY_TAB:
            cycle_animation(state);
            return SULFUR_EVENT_STOP;
        case KEY_SPACE:
            toggle_playback(state);
            return SULFUR_EVENT_STOP;
        case KEY_L:
            seek_or_speed_animation(state, 0.0, 0.0, true);
            return SULFUR_EVENT_STOP;
        case KEY_R:
            if (state->scene_current && state->document_runtime != NULL && state->instance != NULL) {
                state->anim_rest = true;
                (void)sulfur_scene_document_runtime_play_animation(state->document_runtime,
                    SULFUR_SCENE_DOCUMENT_NONE, NULL);
                sulfur_scene_instance_reset(state->instance);
                (void)sulfur_scene_instance_set_material_variant(state->instance, state->material_variant);
                (void)apply_environment(state);
                (void)sulfur_scene_document_runtime_select_viewpoint(state->document_runtime, state->camera_index,
                    viewport_aspect(state), state->runtime_now);
                (void)sulfur_scene_document_runtime_step(state->document_runtime, state->runtime_now,
                    viewport_aspect(state));
                state->scene_dirty = state->redraw = true;
                update_button_labels(state);
                note(state, false, "Reset to rest pose");
            }
            return SULFUR_EVENT_STOP;
        case KEY_M:
            cycle_material_variant(state);
            return SULFUR_EVENT_STOP;
        case KEY_P:
            state->env_preset = (env_preset)((state->env_preset + 1U) % ENV_PRESET_COUNT);
            (void)apply_environment(state);
            update_button_labels(state);
            note(state, false, "Environment · %s", env_preset_name(state->env_preset));
            return SULFUR_EVENT_STOP;
        case KEY_1: case KEY_2: case KEY_3: case KEY_4: case KEY_5:
            state->env_preset = (env_preset)(event->control_index - KEY_1);
            (void)apply_environment(state);
            update_button_labels(state);
            note(state, false, "Environment · %s", env_preset_name(state->env_preset));
            return SULFUR_EVENT_STOP;
        case KEY_B:
            state->env_background = !state->env_background;
            (void)apply_environment(state);
            note(state, false, "Environment background · %s", state->env_background ? "Visible" : "Hidden");
            return SULFUR_EVENT_STOP;
        case KEY_T:
            state->tone_map = state->tone_map == SULFUR_GRAPHICS_TONE_MAP_ACES ? SULFUR_GRAPHICS_TONE_MAP_REINHARD :
                state->tone_map == SULFUR_GRAPHICS_TONE_MAP_REINHARD ? SULFUR_GRAPHICS_TONE_MAP_NONE :
                SULFUR_GRAPHICS_TONE_MAP_ACES;
            state->scene_dirty = state->redraw = true;
            update_button_labels(state);
            note(state, false, "Tone mapping · %s", tone_map_name(state->tone_map));
            return SULFUR_EVENT_STOP;
        case KEY_K:
            state->light_mode = (light_mode)((state->light_mode + 1U) % LIGHT_MODE_COUNT);
            state->scene_dirty = state->redraw = true;
            update_button_labels(state);
            note(state, false, "Lighting · %s", light_mode_name(state->light_mode));
            return SULFUR_EVENT_STOP;
        case KEY_O:
            state->shadows = !state->shadows;
            state->scene_dirty = state->redraw = true;
            note(state, false, "Shadows · %s", state->shadows ? "Enabled" : "Disabled");
            return SULFUR_EVENT_STOP;
        case KEY_N:
            if (!inspecting && state->scene_current) {
                state->navigation_mode = (sulfur_scene_navigation_mode)((state->navigation_mode + 1U) % 4U);
                state->movement = state->drag = 0U;
                note(state, false, "Navigation · %s", nav_mode_name(state->navigation_mode));
            }
            return SULFUR_EVENT_STOP;
        case KEY_HOME:
            if (!inspecting && state->scene_current) {
                const bool fit = (event->modifiers & SULFUR_INPUT_MOD_SHIFT) != 0U;
                (void)navigate(state, (sulfur_scene_navigation_motion){0}, false, !fit, fit);
            }
            return SULFUR_EVENT_STOP;
        default:
            break;
        }
    }

    if (inspecting && event->kind == SULFUR_INPUT_SCROLLED && event->control_index == 0U && event->value != 0.0) {
        if (event->value > 0.0) {
            state->scroll = state->scroll < 3U ? 0U : state->scroll - 3U;
        } else {
            state->scroll = state->last_scroll - state->scroll < 3U ? state->last_scroll : state->scroll + 3U;
        }
        state->redraw = true;
        return SULFUR_EVENT_CONTINUE;
    }

    if (!state->scene_current || inspecting) {
        return SULFUR_EVENT_CONTINUE;
    }

    const bool moving_mode = state->navigation_mode == SULFUR_SCENE_NAV_WALK ||
        state->navigation_mode == SULFUR_SCENE_NAV_FLY;
    if (event->kind == SULFUR_INPUT_KEY_PRESSED || event->kind == SULFUR_INPUT_KEY_RELEASED) {
        static const uint32_t move_keys[] = {KEY_W, KEY_A, KEY_S, KEY_D, KEY_Q, KEY_E};
        for (unsigned i = 0; i < sizeof(move_keys) / sizeof(*move_keys); ++i) {
            if (event->control_index == move_keys[i]) {
                if (event->kind == SULFUR_INPUT_KEY_RELEASED) {
                    state->movement &= ~(1U << i);
                } else if (moving_mode && (i < 4U || state->navigation_mode == SULFUR_SCENE_NAV_FLY)) {
                    if (state->movement == 0U) {
                        state->navigation_time = monotonic_now();
                    }
                    state->movement |= 1U << i;
                }
            }
        }
    }

    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (event->kind == SULFUR_INPUT_BUTTON_PRESSED || event->kind == SULFUR_INPUT_BUTTON_RELEASED) {
        sulfur_input_control control;
        if (sulfur_input_control_get(state->input, event->device_id, event->control_index, &control) ==
                SULFUR_STATUS_SUCCESS && (control.native_code == BTN_LEFT || control.native_code == BTN_MIDDLE)) {
            if (event->kind == SULFUR_INPUT_BUTTON_RELEASED && control.native_code == state->drag) {
                state->drag = 0U;
            } else if (event->kind == SULFUR_INPUT_BUTTON_PRESSED && viewport_contains(state, event->x, event->y)) {
                state->pointer_x = event->x;
                state->pointer_y = event->y;
                if (state->navigation_mode == SULFUR_SCENE_NAV_LOOKAT && control.native_code == BTN_LEFT) {
                    status = navigate(state, (sulfur_scene_navigation_motion){0}, true, false, false);
                } else {
                    state->drag = control.native_code;
                }
            }
        }
    } else if (event->kind == SULFUR_INPUT_POINTER_MOVED || event->kind == SULFUR_INPUT_POINTER_ENTERED) {
        state->pointer_in_scene = viewport_contains(state, event->x, event->y);
        const double dx = event->x - state->pointer_x;
        const double dy = event->y - state->pointer_y;
        state->pointer_x = event->x;
        state->pointer_y = event->y;
        if (state->drag != 0U && (dx != 0.0 || dy != 0.0)) {
            sulfur_scene_navigation_motion motion = {0};
            if (state->drag == BTN_LEFT) {
                motion.yaw = -0.007 * dx;
                motion.pitch = -0.007 * dy;
            } else if (state->navigation_mode == SULFUR_SCENE_NAV_EXAMINE && state->scene_bounds.height > 0U) {
                motion.pan_x = -dx / (double)state->scene_bounds.height;
                motion.pan_y = dy / (double)state->scene_bounds.height;
            }
            status = navigate(state, motion, false, false, false);
        }
    } else if (event->kind == SULFUR_INPUT_SCROLLED && event->control_index == 0U && event->value != 0.0) {
        if (state->pointer_in_scene && state->navigation_mode == SULFUR_SCENE_NAV_EXAMINE) {
            status = navigate(state, (sulfur_scene_navigation_motion){.zoom = event->value * 0.12},
                false, false, false);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        note(state, true, "Navigation failed · %s", sulfur_status_string(status));
    }
    return SULFUR_EVENT_CONTINUE;
}

typedef struct inspector {
    sulfur_graphics_target *target;
    sulfur_status status;
    float x, baseline, width;
    size_t row, offset, capacity;
} inspector;

static void draw_label(inspector *view, sulfur_graphics_color color, float x, float y, float size, float max,
    const char *format, ...)
{
    if (view->status != SULFUR_STATUS_SUCCESS || max <= 0.f) {
        return;
    }
    char buffer[512];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    for (size_t i = 0; buffer[i] != '\0'; ++i) {
        if ((unsigned char)buffer[i] < 32U) {
            buffer[i] = ' ';
        }
    }
    view->status = sulfur_graphics_draw_text(view->target, buffer, x, y, size, max, color);
}

static void draw_row(inspector *view, sulfur_graphics_color color, unsigned indent, const char *format, ...)
{
    const size_t index = view->row++;
    if (index < view->offset || index - view->offset >= view->capacity) {
        return;
    }
    char buffer[512];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    const float x = indent > 10U ? 120.0f : 12.0f * (float)indent;
    draw_label(view, color, view->x + x, view->baseline + 20.f * (float)(index - view->offset),
        14.f, view->width - x, "%s", buffer);
}

static void draw_layout_label(inspector *view, const gallery *state, sulfur_layout_rect bounds,
    sulfur_graphics_color color, float size, sulfur_graphics_text_alignment alignment, const char *format, ...)
{
    if (view->status != SULFUR_STATUS_SUCCESS || bounds.width < 1.0) {
        return;
    }
    char buffer[512];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    for (size_t i = 0; buffer[i] != '\0'; ++i) {
        if ((unsigned char)buffer[i] < 32U) {
            buffer[i] = ' ';
        }
    }
    const float baseline = sulfur_graphics_text_baseline(state->graphics, (float)bounds.y, (float)bounds.height, size);
    view->status = sulfur_graphics_draw_font_text(view->target, state->font, buffer, (float)bounds.x, baseline,
        size, (float)bounds.width, alignment, color);
}

static void fill_inspector(gallery *state, inspector *left_col, inspector *right_col)
{
    const gltf_remote_scene *remote = state->shown_remote;
    const sulfur_scene_asset *asset = state->instance != NULL ? sulfur_scene_instance_get_asset(state->instance) : NULL;

    draw_row(left_col, color_accent, 0U, "Model & Asset Metadata");
    if (state->catalog_note[0] != '\0') {
        draw_row(left_col, color_muted, 1U, "Catalog · %s", state->catalog_note);
    }
    if (remote != NULL) {
        draw_row(left_col, color_bright, 1U, "Source · %s",
            remote->effective_url[0] != '\0' ? remote->effective_url : remote->source_url);
        if (remote->metadata.parsed) {
            draw_row(left_col, color_bright, 1U, "Container · %s · glTF %s%s%s",
                remote->metadata.is_glb ? "GLB binary" : "glTF JSON",
                remote->metadata.version[0] != '\0' ? remote->metadata.version : "2.0",
                remote->metadata.min_version[0] != '\0' ? " · min " : "",
                remote->metadata.min_version);
            if (remote->metadata.generator[0] != '\0') {
                draw_row(left_col, color_muted, 1U, "Generator · %s", remote->metadata.generator);
            }
            if (remote->metadata.copyright[0] != '\0') {
                draw_row(left_col, color_muted, 1U, "Copyright · %s", remote->metadata.copyright);
            }
        }
    }

    if (remote != NULL && remote->metadata.scene_count != 0U) {
        draw_row(left_col, color_accent, 0U, "Scenes (%zu) · G to switch", remote->metadata.scene_count);
        for (size_t i = 0; i < remote->metadata.scene_count; ++i) {
            const bool active = i == state->active_scene;
            const bool is_default = i == remote->metadata.default_scene;
            draw_row(left_col, active ? color_accent : color_bright, 1U, "%s[%zu] %s%s",
                active ? "▶ " : "  ", i + 1U, remote->metadata.scene_names[i],
                is_default ? " (default)" : "");
        }
    }

    draw_row(left_col, color_accent, 0U, "Extension Support Information");
    if (remote != NULL && remote->metadata.parsed) {
        if (remote->metadata.extensions_used_count == 0U && remote->metadata.extensions_required_count == 0U) {
            draw_row(left_col, color_muted, 1U, "Core glTF 2.0 (no extensions declared)");
        } else {
            draw_row(left_col, remote->metadata.unsupported_required_count != 0U ? color_warning : color_bright, 1U,
                "%zu used (%zu supported, %zu unsupported) · %zu required (%zu unsupported)",
                remote->metadata.extensions_used_count, remote->metadata.supported_used_count,
                remote->metadata.unsupported_used_count, remote->metadata.extensions_required_count,
                remote->metadata.unsupported_required_count);
            for (size_t i = 0; i < remote->metadata.extensions_used_count; ++i) {
                const char *ext = remote->metadata.extensions_used[i];
                bool required = false;
                for (size_t j = 0; j < remote->metadata.extensions_required_count; ++j) {
                    if (strcmp(ext, remote->metadata.extensions_required[j]) == 0) {
                        required = true;
                        break;
                    }
                }
                const bool supported = gltf_extension_supported(ext);
                draw_row(left_col, supported ? color_bright : color_warning, 1U, "%s · %s · %s",
                    ext, required ? "Required" : "Optional", supported ? "Supported" : "Unsupported");
            }
        }
    }
    size_t supported_count = 0U;
    const char *const *supported = gltf_supported_extensions(&supported_count);
    draw_row(left_col, color_muted, 1U, "Sulfur supports %zu glTF 2.0 extensions:", supported_count);
    for (size_t i = 0; i < supported_count; i += 2U) {
        if (i + 1U < supported_count) {
            draw_row(left_col, color_muted, 2U, "%s, %s", supported[i], supported[i + 1U]);
        } else {
            draw_row(left_col, color_muted, 2U, "%s", supported[i]);
        }
    }

    if (asset != NULL) {
        draw_row(left_col, color_accent, 0U, "Cameras (%u) · V to switch", state->camera_count);
        uint32_t cam_idx = 0U;
        for (uint32_t i = 0; i < asset->node_count; ++i) {
            if (asset->nodes[i].camera == UINT32_MAX || !sulfur_scene_occurrence_exists(asset, i)) {
                continue;
            }
            const sulfur_scene_camera *cam = &asset->cameras[asset->nodes[i].camera];
            const bool active = cam_idx == state->camera_index;
            draw_row(left_col, active ? color_accent : color_bright, 1U, "%s[%u] %s · %s",
                active ? "▶ " : "  ", cam_idx + 1U,
                cam->name != NULL && cam->name[0] != '\0' ? cam->name : "Camera",
                cam->orthographic ? "Orthographic" : "Perspective");
            ++cam_idx;
        }
        draw_row(left_col, color_accent, 0U, "Animations (%u) · Tab / Space / [ ] / , .", asset->clip_count);
        if (asset->clip_count == 0U) {
            draw_row(left_col, color_muted, 1U, "No animation clips");
        } else {
            for (uint32_t i = 0; i < asset->clip_count; ++i) {
                const sulfur_animation_clip *clip = &asset->clips[i];
                const bool active = !state->anim_rest && i == state->anim_clip;
                draw_row(left_col, active ? color_accent : color_bright, 1U, "%s[%u] %s · %.2fs · %u tracks",
                    active ? "▶ " : "  ", i + 1U,
                    clip->name != NULL && clip->name[0] != '\0' ? clip->name : "Clip",
                    clip->end - clip->start, clip->track_count);
            }
        }
        draw_row(left_col, color_accent, 0U, "Material Variants (%u) · M to switch", asset->material_variant_count);
        if (asset->material_variant_count == 0U) {
            draw_row(left_col, color_muted, 1U, "No KHR_materials_variants declared");
        } else {
            draw_row(left_col, state->material_variant == UINT32_MAX ? color_accent : color_bright, 1U,
                "%sDefault materials", state->material_variant == UINT32_MAX ? "▶ " : "  ");
            for (uint32_t i = 0; i < asset->material_variant_count; ++i) {
                const bool active = state->material_variant == i;
                draw_row(left_col, active ? color_accent : color_bright, 1U, "%s[%u] %s (%u bindings)",
                    active ? "▶ " : "  ", i + 1U,
                    asset->material_variants[i].name != NULL ? asset->material_variants[i].name : "Variant",
                    asset->material_variants[i].binding_count);
            }
        }
    }

    draw_row(right_col, color_accent, 0U, "Loading & Rendering Diagnostics");
    bool any_diag = false;
    if (remote != NULL && remote->diagnostic.kind != SULFUR_SCENE_DOCUMENT_DIAGNOSTIC_NONE) {
        any_diag = true;
        draw_row(right_col, color_warning, 1U, "[%s] %s",
            diagnostic_kind_name(remote->diagnostic.kind),
            remote->diagnostic.reason[0] != '\0' ? remote->diagnostic.reason :
            sulfur_status_string(remote->diagnostic.status));
        if (remote->diagnostic.subject[0] != '\0') {
            draw_row(right_col, color_muted, 2U, "Subject · %s", remote->diagnostic.subject);
        }
        if (remote->diagnostic.source[0] != '\0') {
            draw_row(right_col, color_muted, 2U, "Source · %s", remote->diagnostic.source);
        }
    }
    if (state->render_issue[0] != '\0') {
        any_diag = true;
        draw_row(right_col, color_warning, 1U, "[Vulkan] %s", state->render_issue);
    }
    if (remote != NULL && remote->metadata.unsupported_used_count != 0U) {
        any_diag = true;
        draw_row(right_col, color_warning, 1U, "%zu optional extension(s) outside Sulfur support",
            remote->metadata.unsupported_used_count);
    }
    if (state->gfx_stats.unsupported_lights != 0U) {
        any_diag = true;
        draw_row(right_col, color_warning, 1U, "%zu unsupported scene light(s)", state->gfx_stats.unsupported_lights);
    }
    if (!any_diag) {
        draw_row(right_col, color_bright, 1U, "No loading or rendering diagnostics");
    }

    draw_row(right_col, color_accent, 0U, "Geometry & Resource Statistics");
    if (asset != NULL) {
        char buf_a[32], buf_b[32], buf_c[32];
        draw_row(right_col, color_bright, 1U, "Geometry · %" PRIu64 " verts · %" PRIu64 " tris · %u meshes · %u sections",
            state->geom.vertices, state->geom.triangles, asset->mesh_count, state->geom.sections);
        if (state->geom.lines != 0U || state->geom.points != 0U) {
            draw_row(right_col, color_muted, 1U, "Non-triangle · %" PRIu64 " lines · %" PRIu64 " points",
                state->geom.lines, state->geom.points);
        }
        draw_row(right_col, color_bright, 1U, "Hierarchy · %u nodes (%u defs, %u occ) · %u materials · %u images",
            asset->node_count, state->scene_stats.definitions, state->scene_stats.occurrences,
            asset->material_count, asset->material_image_count);
        draw_row(right_col, color_muted, 1U, "Deformation · %u skins (%u joints) · %u morph meshes (%u targets)",
            state->geom.skinned_meshes, state->geom.skin_joints, state->geom.morphed_meshes, state->geom.morph_targets);
        format_bytes(state->gfx_stats.mesh_device_bytes, buf_a, sizeof(buf_a));
        format_bytes(state->gfx_stats.texture_upload_bytes, buf_b, sizeof(buf_b));
        format_bytes(state->scene_stats.owned_asset_bytes + state->scene_stats.owned_instance_bytes, buf_c, sizeof(buf_c));
        draw_row(right_col, color_bright, 1U, "Renderer · %u visible · %zu sections · %zu draw calls · %zu lights",
            state->gfx_stats.visible_occurrences, state->gfx_stats.draw_sections,
            state->mesh_draw_calls, state->gfx_stats.resolved_lights);
        draw_row(right_col, color_muted, 1U, "Memory · GPU mesh %s · GPU tex %s (%u) · Scene host %s",
            buf_a, buf_b, state->gfx_stats.textures, buf_c);
        format_bytes(state->gfx_stats.environment_device_bytes, buf_a, sizeof(buf_a));
        format_bytes(state->gfx_stats.shadow_device_bytes, buf_b, sizeof(buf_b));
        draw_row(right_col, color_muted, 1U, "Buffers · GPU env %s · GPU shadow %s · %llu mesh uploads",
            buf_a, buf_b, (unsigned long long)state->gfx_stats.mesh_uploads);
    }
    if (remote != NULL && remote->metadata.parsed) {
        char decl_buf[32];
        format_bytes(remote->metadata.declared_buffer_bytes, decl_buf, sizeof(decl_buf));
        draw_row(right_col, color_muted, 1U, "glTF tables · %zu buffers (%s) · %zu views · %zu accessors",
            remote->metadata.buffer_count, decl_buf, remote->metadata.buffer_view_count,
            remote->metadata.accessor_count);
        draw_row(right_col, color_muted, 1U, "glTF resources · %zu textures · %zu images · %zu samplers",
            remote->metadata.texture_count, remote->metadata.image_count, remote->metadata.sampler_count);
    }

    draw_row(right_col, color_accent, 0U, "Lighting & Environmental Controls");
    draw_row(right_col, color_bright, 1U, "Environment · %s · Sky %s · Yaw %.0f° · Exposure %+.2f EV",
        env_preset_name(state->env_preset), state->env_background ? "On" : "Off",
        fmodf(state->env_yaw * 57.29578f + 360.f, 360.f), state->exposure_ev);
    draw_row(right_col, color_bright, 1U, "Lighting · %s · Tone %s · Shadows %s · Scene lights %u",
        light_mode_name(state->light_mode), tone_map_name(state->tone_map),
        state->shadows ? "On" : "Off", asset != NULL ? asset->light_count : 0U);
    draw_row(right_col, color_muted, 1U, "Navigation · %s · Left drag orbit · Mid pan · Scroll zoom",
        nav_mode_name(state->navigation_mode));

    if (remote != NULL) {
        char xfer[32];
        format_bytes(remote->total_downloaded_bytes, xfer, sizeof(xfer));
        draw_row(right_col, color_accent, 0U, "Retrieved Resources (%zu transfers · %s · %.0f ms)",
            remote->transfer_count, xfer, remote->load_ms);
        for (size_t i = 0; i < remote->transfer_count; ++i) {
            const gltf_transfer_record *rec = &remote->transfers[i];
            char sz[32];
            format_bytes(rec->size, sz, sizeof(sz));
            const char *name = rec->reference != NULL ? rec->reference : "";
            const char *short_name = strrchr(name, '/');
            draw_row(right_col, rec->status == SULFUR_STATUS_SUCCESS ? color_muted : color_warning, 1U,
                "%s %s · %s · %s",
                rec->external ? "[ext]" : "[root]",
                short_name != NULL ? short_name + 1 : name,
                rec->status == SULFUR_STATUS_SUCCESS ? sz : sulfur_status_string(rec->status),
                rec->status == SULFUR_STATUS_SUCCESS ? "OK" :
                (rec->failure_reason[0] != '\0' ? rec->failure_reason : "Failed"));
        }
    }
}

static sulfur_status draw_loading_spinner(sulfur_graphics_target *target, sulfur_layout_rect viewport)
{
    const float turn = 6.28318530718f;
    const float angle = (float)fmod(monotonic_now(), 1.4) * (turn / 1.4f);
    const float orbit = fminf(34.f, (float)fmin(viewport.width, viewport.height) * .28f);
    const float radius = orbit * .19f;
    const float cx = (float)(viewport.x + viewport.width * .5);
    const float cy = (float)(viewport.y + viewport.height * .5);
    if (orbit <= 0.f) {
        return SULFUR_STATUS_SUCCESS;
    }
    for (unsigned i = 0; i < 6U; ++i) {
        const float phase = angle + (float)i * (turn / 6.f);
        const float x = cx + orbit * cosf(phase);
        const float y = cy + orbit * sinf(phase);
        float points[12];
        for (unsigned j = 0; j < 6U; ++j) {
            const float corner = phase + (float)j * (turn / 6.f);
            points[j * 2U] = x + radius * cosf(corner);
            points[j * 2U + 1U] = y + radius * sinf(corner);
        }
        const sulfur_graphics_path_contour hexagon = {.points = points, .point_count = 6U};
        sulfur_graphics_color color = color_accent;
        color.alpha = .35f + .13f * (float)i;
        const sulfur_status status = sulfur_graphics_fill_path(target, &hexagon, 1U,
            SULFUR_GRAPHICS_FILL_NONZERO, color);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status draw_chrome(gallery *state, sulfur_graphics_target *target, const sulfur_window_information *info)
{
    const float width = (float)info->logical_width;
    const float height = (float)info->logical_height;
    const sulfur_layout_rect viewport = state->bounds[PANE_VIEWPORT];
    const sulfur_layout_rect footer = state->bounds[PANE_FOOTER];
    const float left = (float)viewport.x;
    const float available = (float)viewport.width;
    const float right = left + available;
    const float middle = left + available * .48f;
    const float panel_top = (float)viewport.y;
    const float panel_bottom = panel_top + (float)viewport.height;
    const float footer_left = (float)footer.x + 12.f;
    const float footer_top = (float)footer.y + 7.f;
    const float footer_width = (float)footer.width - 24.f;

    inspector view = {.target = target, .status = sulfur_graphics_clear(target, color_background)};
    if (view.status == SULFUR_STATUS_SUCCESS) {
        view.status = sulfur_graphics_set_orthographic(target, 0.f, width, 0.f, height);
    }

    const bool loading = state->load != NULL;
    const bool ready = state->scene_current && !loading;
    const bool has_renderer = ready && state->renderer != NULL && !state->render_blocked;
    const bool inspecting = !loading && (!has_renderer || state->inspect);

    if ((inspecting || loading) && view.status == SULFUR_STATUS_SUCCESS) {
        view.status = sulfur_graphics_fill_rect(target, left, panel_top, available,
            panel_bottom - panel_top, color_panel);
    }
    if (inspecting && view.status == SULFUR_STATUS_SUCCESS) {
        view.status = sulfur_graphics_fill_rect(target, middle, panel_top + 10.f, 1.f,
            panel_bottom - panel_top - 20.f, color_divider);
    }
    if (loading && view.status == SULFUR_STATUS_SUCCESS) {
        view.status = draw_loading_spinner(target, viewport);
    }

    if (state->direct_mode) {
        const char *short_name = strrchr(state->direct_location, '/');
        draw_layout_label(&view, state, state->bounds[PANE_NAV_TITLE], color_bright, 18.f,
            SULFUR_GRAPHICS_TEXT_LEFT, "Direct   %s", short_name != NULL ? short_name + 1 : state->direct_location);
        draw_layout_label(&view, state, state->bounds[PANE_FEATURE], color_accent, 14.f,
            SULFUR_GRAPHICS_TEXT_LEFT, "Khronos glTF 2.0%s", has_renderer ? " · I Inspect" : "");
        draw_layout_label(&view, state, state->bounds[PANE_FILENAME], color_muted, 14.f,
            SULFUR_GRAPHICS_TEXT_CENTER, "%s", short_name != NULL ? short_name + 1 : state->direct_location);
    } else if (state->selected_model < state->catalog.count) {
        const gltf_catalog_entry *entry = &state->catalog.entries[state->selected_model];
        const size_t vi = state->selected_variant < entry->variant_count ? state->selected_variant : 0U;
        draw_layout_label(&view, state, state->bounds[PANE_NAV_TITLE], color_bright, 18.f,
            SULFUR_GRAPHICS_TEXT_LEFT, "%zu / %zu   %s",
            state->selected_model + 1U, state->catalog.count, entry->label);
        draw_layout_label(&view, state, state->bounds[PANE_FEATURE], color_accent, 14.f,
            SULFUR_GRAPHICS_TEXT_LEFT, "%s", entry->tags[0] != '\0' ? entry->tags : "glTF 2.0");
        draw_layout_label(&view, state, state->bounds[PANE_FILENAME], color_muted, 14.f,
            SULFUR_GRAPHICS_TEXT_CENTER, "%s · %s",
            entry->variant_count != 0U ? entry->variants[vi].filename : entry->name,
            entry->variant_count != 0U ? entry->variants[vi].kind : "glTF");
    }

    if (ready && state->instance != NULL) {
        bool ortho = false;
        const char *cam = active_camera_name(state, &ortho);
        char tris[32];
        format_count(state->geom.triangles, tris, sizeof(tris));
        const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(state->instance);
        if (!state->anim_rest && state->anim_clip < asset->clip_count) {
            const sulfur_animation_clip *clip = &asset->clips[state->anim_clip];
            draw_layout_label(&view, state, state->bounds[PANE_VIEWPOINT], color_bright, 14.f,
                SULFUR_GRAPHICS_TEXT_RIGHT, "%s · %.1f/%.1fs %+.1f× · %s tris",
                cam, state->playback.time - clip->start, clip->end - clip->start, state->playback.speed, tris);
        } else {
            draw_layout_label(&view, state, state->bounds[PANE_VIEWPOINT], color_bright, 14.f,
                SULFUR_GRAPHICS_TEXT_RIGHT, "%s (%s) · %s tris · EV %+.1f",
                cam, ortho ? "Ortho" : "Persp", tris, state->exposure_ev);
        }
    }

    if (inspecting) {
        draw_label(&view, color_accent, left + 14.f, panel_top + 28.f, 15.f, middle - left - 24.f,
            "Metadata, extensions, cameras, animations & variants");
        draw_label(&view, color_accent, middle + 14.f, panel_top + 28.f, 15.f, right - middle - 24.f,
            "Diagnostics, geometry/resource stats, lighting & transfers");
        const size_t rows = (size_t)fmaxf(0.f, (panel_bottom - panel_top - 56.f) / 20.f);
        inspector left_col = {.target = target, .status = view.status, .x = left + 14.f,
            .baseline = panel_top + 52.f, .width = middle - left - 24.f, .offset = state->scroll, .capacity = rows};
        inspector right_col = left_col;
        right_col.x = middle + 14.f;
        right_col.width = right - middle - 24.f;
        fill_inspector(state, &left_col, &right_col);
        if (view.status == SULFUR_STATUS_SUCCESS) {
            view.status = left_col.status != SULFUR_STATUS_SUCCESS ? left_col.status : right_col.status;
        }
        const size_t longest = left_col.row > right_col.row ? left_col.row : right_col.row;
        state->last_scroll = longest > rows ? longest - rows : 0U;
        if (state->scroll > state->last_scroll) {
            state->scroll = state->last_scroll;
            state->redraw = true;
        }
    }

    float hint_width = 0.f;
    if (view.status == SULFUR_STATUS_SUCCESS) {
        view.status = sulfur_graphics_text_measure(state->graphics, "F11 Fullscreen · I Inspect", 13.f, &hint_width);
    }
    const float hint_space = footer_width > hint_width * 2.f ? hint_width + 16.f : 0.f;
    draw_label(&view, loading ? color_accent : state->error ? color_warning : color_accent,
        footer_left, footer_top + 19.f, 15.f, footer_width - hint_space, "%s", state->status);
    if (hint_space > 0.f) {
        draw_label(&view, color_muted, footer_left + footer_width - hint_width, footer_top + 19.f,
            13.f, hint_width + 1.f, "F11 Fullscreen · I Inspect");
    }
    draw_label(&view, color_muted, footer_left, footer_top + 44.f, 12.5f, footer_width,
        inspecting && state->last_scroll != 0U ?
        "Scroll for more · I return to 3D · PgUp/PgDn model · F format · G scene · V cam · Tab anim · M variant" :
        "Drag orbit · Mid pan · Scroll zoom · PgUp/PgDn model · F fmt · G scene · V cam · Tab/Space anim · M var · P/B/H/J/-/+ env · T tone · K light · Home reset");

    if (view.status == SULFUR_STATUS_SUCCESS) {
        view.status = sulfur_ui_render(state->ui, target, info->display_scale);
    }
    return view.status;
}

static sulfur_status draw_3d_scene(gallery *state, sulfur_graphics_target *target, float aspect)
{
    static const sulfur_graphics_light studio_rig[] = {
        {
            .type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL,
            .enabled = true,
            .color = {1.f, .97f, .92f},
            .direction = {-.48f, -.65f, -.59f},
            .intensity = 2.4f,
            .shadow_requested = true,
            .shadow_intensity = 0.85f,
            .shadow_resolution = 1024U,
            .shadow_filter = SULFUR_GRAPHICS_SHADOW_PCF,
            .shadow_filter_radius = 1U,
        },
        {
            .type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL,
            .enabled = true,
            .color = {.72f, .84f, 1.f},
            .direction = {.62f, .35f, .70f},
            .intensity = 0.85f,
        },
        {
            .type = SULFUR_GRAPHICS_LIGHT_AMBIENT,
            .enabled = true,
            .color = {.85f, .90f, 1.f},
            .intensity = 0.25f,
        },
    };
    sulfur_graphics_scene_draw params = {
        .depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK},
        .prepared_environment = state->env_preset != ENV_OFF ? state->environments[state->env_preset] : NULL,
        .tone_map = state->tone_map,
        .draw_background = state->env_background && state->env_preset != ENV_OFF,
        .unlit = state->light_mode == LIGHT_UNLIT,
        .shadow_atlas_size = state->shadows ? 2048U : 0U,
    };
    if (state->light_mode == LIGHT_AUTO) {
        params.fallback_lights = studio_rig;
        params.fallback_light_count = sizeof(studio_rig) / sizeof(*studio_rig);
    } else if (state->light_mode == LIGHT_STUDIO_PLUS_SCENE) {
        params.additional_lights = studio_rig;
        params.additional_light_count = 2U;
    }

    sulfur_status status = sulfur_graphics_scene_renderer_prepare(state->renderer, SULFUR_DEFORMATION_AUTO);
    if (status == SULFUR_STATUS_RESOURCE_BUSY && target != NULL) {
        status = sulfur_graphics_target_wait(target);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_scene_renderer_prepare(state->renderer, SULFUR_DEFORMATION_AUTO);
        }
    }
    const uint32_t occ = sulfur_scene_instance_binding(state->instance, SULFUR_SCENE_BIND_VIEWPOINT).occurrence;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_scene_camera_prepare(state->instance, occ, aspect, &params.camera);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target, (sulfur_graphics_color){.045f, .058f, .085f, 1.f});
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        sulfur_graphics_scene_renderer_mesh_upload_pending(state->renderer)) {
        params.shadow_atlas_size = 0U;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_scene_renderer_draw(state->renderer, target, &params);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        (void)sulfur_graphics_scene_renderer_get_stats(state->renderer, &state->gfx_stats);
        (void)sulfur_graphics_scene_renderer_get_mesh_draw_calls(state->renderer, &state->mesh_draw_calls);
        (void)sulfur_scene_instance_get_stats(state->instance, &state->scene_stats);
    }
    return status;
}

static sulfur_status render_scene_pane(gallery *state)
{
    if (!state->scene_dirty) {
        const sulfur_status reuse = sulfur_pane_frame_reuse(state->scene_pane);
        if (reuse != SULFUR_STATUS_RESOURCE_BUSY) {
            return reuse;
        }
    }
    sulfur_status status = sulfur_pane_frame_begin(state->scene_pane, &state->scene_target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = draw_3d_scene(state, state->scene_target, viewport_aspect(state));
    const sulfur_status end = sulfur_pane_frame_end(state->scene_pane);
    const bool upload_pending = state->renderer != NULL &&
        sulfur_graphics_scene_renderer_mesh_upload_pending(state->renderer);
    if (status == SULFUR_STATUS_SUCCESS && end == SULFUR_STATUS_SUCCESS && !upload_pending) {
        state->scene_dirty = false;
    } else if (upload_pending) {
        state->scene_dirty = true;
        state->redraw = true;
    }
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

static sulfur_status render_frame(gallery *state, sulfur_pane *pane, const sulfur_window_information *info, bool *presented)
{
    sulfur_graphics_target *target;
    const bool show_scene = state->scene_current && state->load == NULL &&
        state->renderer != NULL && !state->inspect && !state->render_blocked;
    sulfur_status status = sulfur_pane_set_visible(state->scene_pane, show_scene);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_begin(state->window, &target);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_pane_frame_begin(pane, &target);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_chrome(state, target, info);
        const sulfur_status end = sulfur_pane_frame_end(pane);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && show_scene) {
        status = render_scene_pane(state);
        if (status != SULFUR_STATUS_SUCCESS && status != SULFUR_STATUS_DEVICE_LOST) {
            state->render_blocked = true;
            snprintf(state->render_issue, sizeof(state->render_issue), "Vulkan render failed · %s",
                sulfur_status_string(status));
            fprintf(stderr, "glTF rendering failure · %s\n", state->render_issue);
            note(state, true, "%s", state->render_issue);
            status = sulfur_pane_set_visible(state->scene_pane, false);
        }
    }
    const sulfur_status end = sulfur_window_frame_present(state->window, presented);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

static sulfur_status setup_layout(gallery *state, sulfur_pane *root)
{
    const sulfur_layout_size fill = {SULFUR_LAYOUT_SIZE_FILL, 1.0};
    const sulfur_pane_layout root_layout = {.mode = SULFUR_PANE_LAYOUT_COLUMN, .horizontal = SULFUR_LAYOUT_STRETCH_X};
    const sulfur_pane_layout nav_row = {.mode = SULFUR_PANE_LAYOUT_ROW, .vertical = SULFUR_LAYOUT_MIDDLE, .gap = 10,
        .padding = {.left = 12, .right = 12, .top = 7, .bottom = 7}};
    const sulfur_pane_layout ctrl_row = {.mode = SULFUR_PANE_LAYOUT_ROW, .vertical = SULFUR_LAYOUT_MIDDLE, .gap = 8,
        .padding = {.left = 12, .right = 12, .top = 3, .bottom = 3}};
    const sulfur_pane_layout info_row = {.mode = SULFUR_PANE_LAYOUT_ROW, .vertical = SULFUR_LAYOUT_MIDDLE, .gap = 12,
        .padding = {.left = 12, .right = 12, .top = 4, .bottom = 4}};
    const sulfur_pane_layout leaf = {0};

    const struct {
        const sulfur_pane_layout *layout;
        sulfur_layout_item item;
        uint32_t parent;
        size_t position;
    } panes[LAYOUT_PANES] = {
        [PANE_NAVIGATION] = {&nav_row, {.height = {SULFUR_LAYOUT_SIZE_FIXED, 54}}, LAYOUT_PANES, 0},
        [PANE_NAV_TITLE] = {&leaf, {.width = fill, .height = fill}, PANE_NAVIGATION, 0},
        [PANE_CONTROLS] = {&ctrl_row, {.height = {SULFUR_LAYOUT_SIZE_FIXED, 38}}, LAYOUT_PANES, 1},
        [PANE_INFORMATION] = {&info_row, {.height = {SULFUR_LAYOUT_SIZE_FIXED, 30}}, LAYOUT_PANES, 2},
        [PANE_FEATURE] = {&leaf, {.width = fill, .height = fill}, PANE_INFORMATION, 0},
        [PANE_FILENAME] = {&leaf, {.width = fill, .height = fill}, PANE_INFORMATION, 1},
        [PANE_VIEWPOINT] = {&leaf, {.width = fill, .height = fill}, PANE_INFORMATION, 2},
        [PANE_VIEWPORT] = {&leaf, {.height = fill, .reserve_hidden = true}, LAYOUT_PANES, 3},
        [PANE_FOOTER] = {&leaf, {.height = {SULFUR_LAYOUT_SIZE_FIXED, 62}}, LAYOUT_PANES, 4},
    };
    sulfur_status status = sulfur_pane_set_layout(root, &root_layout);
    for (uint32_t i = 0; i < LAYOUT_PANES && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_pane *parent = panes[i].parent == LAYOUT_PANES ? root : state->layout[panes[i].parent];
        const sulfur_pane_configuration cfg = {.visible = true, .buffered = i == PANE_VIEWPORT, .stacking_order = 1};
        status = sulfur_pane_create(state->window, &cfg, &state->layout[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_set_layout(state->layout[i], panes[i].layout);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_insert_pane(parent, state->layout[i], panes[i].position, &panes[i].item);
        }
    }

    const struct {
        size_t button;
        uint32_t pane;
        size_t position;
        double width, height;
    } placements[] = {
        {BTN_PREVIOUS, PANE_NAVIGATION, 0, 40, 40},
        {BTN_NEXT, PANE_NAVIGATION, 1, 40, 40},
        {BTN_FORMAT, PANE_NAVIGATION, 3, 132, 38},
        {BTN_INSPECT, PANE_NAVIGATION, 4, 88, 38},
        {BTN_REFRESH, PANE_NAVIGATION, 5, 92, 38},
        {BTN_SCENE, PANE_CONTROLS, 0, 108, 30},
        {BTN_CAMERA, PANE_CONTROLS, 1, 102, 30},
        {BTN_ANIM, PANE_CONTROLS, 2, 108, 30},
        {BTN_PLAY, PANE_CONTROLS, 3, 74, 30},
        {BTN_VARIANT, PANE_CONTROLS, 4, 132, 30},
        {BTN_ENV, PANE_CONTROLS, 5, 118, 30},
        {BTN_LIGHT, PANE_CONTROLS, 6, 120, 30},
        {BTN_TONE, PANE_CONTROLS, 7, 112, 30},
    };
    for (size_t i = 0; i < sizeof(placements) / sizeof(*placements) && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_layout_item item = {
            .width = {SULFUR_LAYOUT_SIZE_FIXED, placements[i].width},
            .height = {SULFUR_LAYOUT_SIZE_FIXED, placements[i].height},
        };
        status = sulfur_pane_insert_control(state->layout[placements[i].pane],
            sulfur_ui_button_control(state->buttons[placements[i].button]), placements[i].position, &item);
    }
    state->scene_pane = state->layout[PANE_VIEWPORT];
    return status;
}

static sulfur_status sync_layout_bounds(gallery *state, const sulfur_window_information *info)
{
    sulfur_status status = sulfur_ui_set_region(state->ui, info->id, 0, 0, info->logical_width, info->logical_height);
    for (size_t i = 0; i < LAYOUT_PANES && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_pane_get_layout_bounds(state->layout[i], &state->bounds[i], NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_layout_rect vp = state->bounds[PANE_VIEWPORT];
        const double x = round(vp.x), y = round(vp.y);
        state->scene_bounds = (sulfur_window_rect){
            (int32_t)x, (int32_t)y,
            (uint32_t)(round(vp.x + vp.width) - x),
            (uint32_t)(round(vp.y + vp.height) - y),
        };
        state->scene_dirty = true;
    }
    return status;
}

static int run_headless(gallery *state, uint32_t limit, bool exercise)
{
    const uint32_t width = 1180U, height = 740U;
    state->scene_bounds = (sulfur_window_rect){0, 0, width, height};
    sulfur_graphics_target *offscreen = NULL;
    sulfur_status status = sulfur_graphics_context_create(&state->graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(state->graphics, width, height, &offscreen);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = create_environments(state);
    }
    gltf_remote_scene remote = {0};
    gltf_remote_http_config(&remote.http);
    char target_url[512] = "";
    if (status == SULFUR_STATUS_SUCCESS) {
        if (state->direct_mode) {
            snprintf(target_url, sizeof(target_url), "%s", state->direct_location);
        } else {
            const char *index_url = state->catalog_url[0] != '\0' ? state->catalog_url : GLTF_SAMPLE_ASSETS_INDEX_URL;
            char diag[256] = "";
            if (gltf_catalog_fetch(&remote.http, index_url, NULL, NULL, &state->catalog, diag) ==
                    SULFUR_STATUS_SUCCESS) {
                state->catalog_loaded = true;
            }
            if (state->initial_model_query[0] != '\0') {
                const size_t found = gltf_catalog_find_model(&state->catalog, state->initial_model_query);
                if (found != SIZE_MAX) {
                    state->selected_model = found;
                }
            }
            if (state->selected_model >= state->catalog.count) {
                state->selected_model = 0U;
            }
            state->selected_variant = gltf_catalog_find_variant(
                &state->catalog.entries[state->selected_model], state->preferred_format);
            (void)gltf_catalog_model_url(&state->catalog, state->selected_model, state->selected_variant,
                target_url, sizeof(target_url));
        }
        status = gltf_remote_open(&remote, target_url, state->scene_selection);
        if (status != SULFUR_STATUS_SUCCESS) {
            const sulfur_scene_document_diagnostic *diag = &remote.diagnostic;
            fprintf(stderr, "glTF headless load failed: %s (%s) [%s%s%s]\n",
                diag->reason[0] != '\0' ? diag->reason : sulfur_status_string(status),
                diag->source[0] != '\0' ? diag->source : target_url, diagnostic_kind_name(diag->kind),
                diag->subject[0] != '\0' ? " · " : "", diag->subject);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && !activate_scene_document(state, &remote, false)) {
        status = SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t total = limit != 0U ? limit : 1U;
    const sulfur_scene_asset *asset = state->instance != NULL ? sulfur_scene_instance_get_asset(state->instance) : NULL;
    const uint64_t clip_frames = exercise && asset != NULL ? (uint64_t)asset->clip_count * 3U : 0U;
    const uint32_t variants = exercise && asset != NULL ? asset->material_variant_count : 0U;
    const uint32_t cameras = exercise && state->camera_count > 1U ? state->camera_count : 0U;
    const size_t pixel_bytes = (size_t)width * height * 4U;
    uint8_t *pixels = NULL;
    uint64_t pixels_hash = UINT64_C(14695981039346656037), rendered = 0U, draws = 0U;
    if (exercise && status == SULFUR_STATUS_SUCCESS) {
        pixels = malloc(pixel_bytes);
        if (pixels == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    for (uint64_t f = 0; f < total + clip_frames + variants + cameras && status == SULFUR_STATUS_SUCCESS; ++f) {
        if (f >= total) {
            const uint64_t index = f - total;
            if (index < clip_frames) {
                const uint32_t clip_index = (uint32_t)(index / 3U);
                const sulfur_animation_clip *clip = &asset->clips[clip_index];
                const sulfur_animation_playback sample = {
                    .time = clip->start + (clip->end - clip->start) * (double)(index % 3U) * .5,
                    .paused = true,
                };
                status = sulfur_scene_document_runtime_play_animation(state->document_runtime, clip_index, &sample);
            } else if (index < clip_frames + variants) {
                status = sulfur_scene_instance_set_material_variant(state->instance, (uint32_t)(index - clip_frames));
            } else {
                status = sulfur_scene_document_runtime_select_viewpoint(state->document_runtime,
                    (uint32_t)(index - clip_frames - variants), viewport_aspect(state), state->runtime_now);
            }
        }
        if (f != 0U && status == SULFUR_STATUS_SUCCESS && (exercise || animation_active(state))) {
            state->runtime_now += 1.0 / 60.0;
            status = sulfur_scene_document_runtime_step(state->document_runtime, state->runtime_now,
                (float)width / (float)height);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_begin(offscreen, width, height, 1U);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = state->renderer != NULL ? draw_3d_scene(state, offscreen, (float)width / (float)height) :
                sulfur_graphics_clear(offscreen, color_panel);
            const sulfur_status done = sulfur_graphics_end(offscreen);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = done;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            ++rendered;
            if (pixels != NULL) {
                draws += state->mesh_draw_calls;
                status = sulfur_graphics_target_read_rgba8(offscreen, pixels, pixel_bytes);
                if (status == SULFUR_STATUS_SUCCESS) {
                    pixels_hash = sulfur_example_framebuffer_hash(pixels_hash, pixels, pixel_bytes);
                }
            }
        }
    }
    if (exercise && status == SULFUR_STATUS_SUCCESS) {
        printf("glTF exercise scene %zu/%zu · %" PRIu64 " clip samples · %u variants · %u cameras · "
            "%" PRIu64 " mesh draws · framebuffer checksum %016" PRIx64 "\n",
            state->active_scene + 1U, remote.metadata.scene_count, clip_frames, variants, cameras, draws, pixels_hash);
    }
    free(pixels);
    const sulfur_status released = release_scene(state);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = released;
    }
    gltf_remote_close(&remote);
    destroy_environments(state);
    sulfur_graphics_target_destroy(offscreen);
    if (state->graphics != NULL) {
        const sulfur_status end = sulfur_graphics_context_destroy(state->graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    gltf_catalog_destroy(&state->catalog);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "glTF gallery headless failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    printf("Rendered %" PRIu64 " glTF frames offscreen\n", rendered);
    return 0;
}

static void print_usage(void)
{
    fputs("Usage: gltf [--model N|NAME] [--scene N] [--format VARIANT] [--url URL | --file PATH]\n"
          "            [--catalog URL|PATH] [--frames N] [--once] [--window] [--headless [--exercise]] [--help]\n",
          stderr);
}

int main(int argc, char **argv)
{
    gallery state = {
        .redraw = true,
        .material_variant = UINT32_MAX,
        .env_preset = ENV_STUDIO,
        .env_background = true,
        .exposure_ev = 0.0f,
        .tone_map = SULFUR_GRAPHICS_TONE_MAP_ACES,
        .light_mode = LIGHT_AUTO,
        .shadows = true,
        .playback = {.speed = 1.0, .loop = true},
    };
    if (gltf_catalog_init_fallback(&state.catalog, NULL) != SULFUR_STATUS_SUCCESS) {
        fputs("glTF gallery: failed to initialize catalog\n", stderr);
        return 1;
    }
    uint32_t limit = 0U;
    uint32_t model_index = 0U;
    uint32_t scene_index = 0U;
    bool headless = false, exercise = false;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--help") == 0) {
            print_usage();
            gltf_catalog_destroy(&state.catalog);
            return 0;
        } else if (strcmp(argv[i], "--window") == 0) {
            continue;
        } else if (strcmp(argv[i], "--headless") == 0) {
            headless = true;
        } else if (strcmp(argv[i], "--exercise") == 0) {
            exercise = true;
        } else if (strcmp(argv[i], "--once") == 0) {
            limit = 1U;
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc &&
            sulfur_example_parse_frames(argv[i + 1], &limit)) {
            ++i;
        } else if (strcmp(argv[i], "--model") == 0 && i + 1 < argc) {
            const char *arg = argv[++i];
            snprintf(state.initial_model_query, sizeof(state.initial_model_query), "%s", arg);
            if (!sulfur_example_parse_frames(arg, &model_index)) {
                const size_t found = gltf_catalog_find_model(&state.catalog, arg);
                if (found != SIZE_MAX) {
                    model_index = (uint32_t)(found + 1U);
                }
            }
        } else if (strcmp(argv[i], "--scene") == 0 && i + 1 < argc &&
            sulfur_example_parse_frames(argv[i + 1], &scene_index)) {
            ++i;
        } else if (strcmp(argv[i], "--format") == 0 && i + 1 < argc) {
            snprintf(state.preferred_format, sizeof(state.preferred_format), "%s", argv[++i]);
        } else if ((strcmp(argv[i], "--url") == 0 || strcmp(argv[i], "--file") == 0) && i + 1 < argc) {
            state.direct_mode = true;
            snprintf(state.direct_location, sizeof(state.direct_location), "%s", argv[++i]);
        } else if (strcmp(argv[i], "--catalog") == 0 && i + 1 < argc) {
            snprintf(state.catalog_url, sizeof(state.catalog_url), "%s", argv[++i]);
        } else {
            print_usage();
            gltf_catalog_destroy(&state.catalog);
            return 2;
        }
    }

    if (exercise && !headless) {
        print_usage();
        gltf_catalog_destroy(&state.catalog);
        return 2;
    }
    if (model_index > 0U && (size_t)(model_index - 1U) < state.catalog.count) {
        state.selected_model = (size_t)(model_index - 1U);
    }
    state.scene_selection = scene_index;
    if (!state.direct_mode && state.selected_model < state.catalog.count) {
        state.selected_variant = gltf_catalog_find_variant(
            &state.catalog.entries[state.selected_model], state.preferred_format);
    }
    if (headless) {
        return run_headless(&state, limit, exercise);
    }

    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_window_context *windows = NULL;
    sulfur_input_context *input = NULL;
    sulfur_pane *pane = NULL;
    sulfur_window_information info = {0};
    sulfur_window_configuration window_cfg;
    sulfur_window_configuration_default(&window_cfg);
    window_cfg.title = "Sulfur glTF / GLB Gallery";
    window_cfg.width = 1180U;
    window_cfg.height = 740U;
    window_cfg.min_width = 760U;
    window_cfg.min_height = 440U;

    sulfur_status status = sulfur_event_context_create(NULL, &events);
#define STEP(expr) if (status == SULFUR_STATUS_SUCCESS) status = (expr)
    STEP(sulfur_event_loop_create(events, NULL, &loop));
    state.loop = loop;
    STEP(sulfur_window_context_create(&windows));
    STEP(sulfur_window_attach_event_loop(windows, loop));
    STEP(sulfur_input_context_create(&input));
    STEP(sulfur_window_attach_input(windows, input));
    state.input = input;
    STEP(sulfur_window_create(windows, &window_cfg, &state.window));
    STEP(sulfur_window_context_get_graphics(windows, &state.graphics));
    STEP(sulfur_window_get_default_pane(state.window, &pane));
    STEP(sulfur_graphics_get_default_font(state.graphics, &state.font));
    STEP(create_environments(&state));
    STEP(sulfur_window_get_information(state.window, &info));
    if (status == SULFUR_STATUS_SUCCESS) {
        state.window_id = info.id;
        const sulfur_ui_configuration ui_cfg = {
            .events = events, .loop = loop, .input = input, .graphics = state.graphics,
            .context_id = 1U, .window_id = info.id,
            .width = info.logical_width, .height = info.logical_height,
        };
        status = sulfur_ui_context_create(&ui_cfg, &state.ui);
    }
    STEP(sulfur_ui_set_theme(state.ui, SULFUR_UI_THEME_DARK));
    static const char *const button_a11y[BUTTON_COUNT] = {
        [BTN_PREVIOUS] = "Previous model",
        [BTN_NEXT] = "Next model",
        [BTN_FORMAT] = "Cycle glTF format variant",
        [BTN_INSPECT] = "Toggle inspector panel",
        [BTN_REFRESH] = "Refresh catalog and model",
        [BTN_SCENE] = "Cycle glTF scene",
        [BTN_CAMERA] = "Cycle camera",
        [BTN_ANIM] = "Cycle animation clip",
        [BTN_PLAY] = "Play or pause animation",
        [BTN_VARIANT] = "Cycle material variant",
        [BTN_ENV] = "Cycle environment lighting preset",
        [BTN_LIGHT] = "Cycle light rig mode",
        [BTN_TONE] = "Cycle tone mapping",
    };
    static const char *const initial_texts[BUTTON_COUNT] = {
        [BTN_FORMAT] = "glTF",
        [BTN_INSPECT] = "Inspect",
        [BTN_REFRESH] = "Refresh",
        [BTN_SCENE] = "Scene 1/1",
        [BTN_CAMERA] = "Cam 1/1",
        [BTN_ANIM] = "No Anim",
        [BTN_PLAY] = "Play",
        [BTN_VARIANT] = "Var: None",
        [BTN_ENV] = "Env: Studio",
        [BTN_LIGHT] = "Light: Auto",
        [BTN_TONE] = "Tone: ACES",
    };
    for (size_t i = 0; i < BUTTON_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_ui_button_create(state.ui, &state.buttons[i]);
        if (i == BTN_PREVIOUS || i == BTN_NEXT) {
            STEP(gallery_arrow_button(state.buttons[i], i == BTN_PREVIOUS, &state.arrows[i]));
        } else {
            STEP(sulfur_ui_button_set_text(state.buttons[i], initial_texts[i]));
        }
        STEP(sulfur_ui_control_set_accessibility(sulfur_ui_button_control(state.buttons[i]), button_a11y[i], NULL));
    }
    sulfur_event_subscription sub;
    STEP(sulfur_event_on(events, &sulfur_ui_event_type, 0, on_ui_event, &state, &sub));
    STEP(sulfur_event_on(events, &sulfur_window_event_type, 0, on_window_event, &state, &sub));
    STEP(sulfur_event_on(events, &sulfur_input_event_type, 0, on_input_event, &state, &sub));
    STEP(setup_layout(&state, pane));
    STEP(sync_layout_bounds(&state, &info));
    state.mesh_upload_budget = 64U;
    if (status == SULFUR_STATUS_SUCCESS) {
        select_model(&state, state.selected_model, state.selected_variant, state.scene_selection, false);
    }

    uint32_t frames = 0U;
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(state.window)) {
        const sulfur_window_information previous = info;
        status = sulfur_window_get_information(state.window, &info);
        if (status == SULFUR_STATUS_SUCCESS &&
            (info.logical_width != previous.logical_width ||
             info.logical_height != previous.logical_height ||
             info.display_scale != previous.display_scale)) {
            status = sync_layout_bounds(&state, &info);
            state.redraw = true;
        }
        STEP(tick_runtime(&state));
        const bool loading = state.load != NULL;
        const bool animating = animation_active(&state);
        const bool finite_render = limit != 0U && !loading;
        if (status == SULFUR_STATUS_SUCCESS && !info.minimized &&
            (state.redraw || sulfur_ui_is_dirty(state.ui) || loading || finite_render)) {
            state.redraw = false;
            bool presented = false;
            status = render_frame(&state, pane, &info, &presented);
            state.redraw |= !presented;
            const bool uploading = state.renderer != NULL &&
                sulfur_graphics_scene_renderer_mesh_upload_pending(state.renderer);
            if (status == SULFUR_STATUS_SUCCESS && presented && finite_render && !uploading && ++frames >= limit) {
                break;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = finite_render && !info.minimized && !state.redraw ? sulfur_event_loop_poll(loop) :
                (loading || animating || state.redraw || state.movement != 0U) ?
                    sulfur_event_loop_wait_timeout(loop, 16666667U) :
                    sulfur_event_loop_wait(loop);
        }
        size_t pending = 0U;
        do {
            STEP(sulfur_event_loop_dispatch(loop, 0U, NULL));
            STEP(sulfur_event_pending(events, &pending, NULL));
        } while (status == SULFUR_STATUS_SUCCESS && pending != 0U);
        STEP(sulfur_ui_last_error(state.ui));
        poll_model_load(&state);
    }
#undef STEP

    if (state.load != NULL) {
        atomic_store_explicit(&state.load->cancelled, true, memory_order_relaxed);
        (void)pthread_join(state.load->thread, NULL);
        gltf_catalog_destroy(&state.load->fetched_catalog);
        gltf_remote_close(&state.load->remote);
        free(state.load);
    }
    const sulfur_status released = release_scene(&state);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = released;
    }
    if (state.shown_load != NULL) {
        gltf_catalog_destroy(&state.shown_load->fetched_catalog);
        gltf_remote_close(&state.shown_load->remote);
        free(state.shown_load);
    }
    destroy_environments(&state);
    sulfur_ui_context_destroy(state.ui);
    sulfur_visual_destroy(state.arrows[0]);
    sulfur_visual_destroy(state.arrows[1]);
    sulfur_window_destroy(state.window);
    sulfur_window_context_destroy(windows);
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    gltf_catalog_destroy(&state.catalog);

    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "glTF gallery: %s\n", sulfur_status_string(status));
        return 1;
    }
    if (limit != 0U && state.error) {
        fprintf(stderr, "glTF gallery: %s\n", state.status);
        return 1;
    }
    return 0;
}
