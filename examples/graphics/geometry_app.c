#define _POSIX_C_SOURCE 200809L

#include "examples/graphics/geometry_gallery.h"
#include "examples/graphics/gallery_arrows.h"
#include "tests/integration/visual_example.h"

#include <ctype.h>
#include "input/input_codes.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static const geom_demo_entry manifest[GEOM_DEMO_COUNT] = {
    {
        .id = GEOM_DEMO_PRIMITIVES,
        .category = GEOM_CAT_GEOMETRY,
        .slug = "primitives",
        .category_name = "Geometry",
        .title = "Spatial Primitive Meshes",
        .summary = "All 11 spatial primitive generators plus non-indexed vs indexed mesh comparison",
    },
    {
        .id = GEOM_DEMO_MESH_CONSTRUCTION,
        .category = GEOM_CAT_GEOMETRY,
        .slug = "mesh-construction",
        .category_name = "Geometry",
        .title = "Shared & Programmatic Mesh Construction",
        .summary = "Concave polygons, mixed topologies, flat/smooth UV seams, shared GPU images, and OBJ",
    },
    {
        .id = GEOM_DEMO_NORMALS,
        .category = GEOM_CAT_NORMALS,
        .slug = "normals",
        .category_name = "Normals",
        .title = "Surface Normals, Crease Angles & Overlays",
        .summary = "Flat, smooth, crease-angle, explicit, nonuniformly scaled normals, and face vectors",
    },
    {
        .id = GEOM_DEMO_MATERIALS_TRADITIONAL,
        .category = GEOM_CAT_MATERIALS,
        .slug = "materials-traditional",
        .category_name = "Materials",
        .title = "Unlit, Traditional & Textured Materials",
        .summary = "Unlit, diffuse, glossy/colored specular, emissive, maps, alpha modes, and spotlights",
    },
    {
        .id = GEOM_DEMO_MATERIALS_PBR,
        .category = GEOM_CAT_MATERIALS,
        .slug = "materials-pbr",
        .category_name = "Materials",
        .title = "Physically Based Metallic-Roughness & HDR",
        .summary = "Metallic/roughness grid, packed ORM, tangent normal maps, HDR emission & tone mapping",
    },
    {
        .id = GEOM_DEMO_LIGHTING_AREA,
        .category = GEOM_CAT_LIGHTING,
        .slug = "lighting-area",
        .category_name = "Lighting",
        .title = "Punctual & Area Light Integration",
        .summary = "Point, rectangle, disk, and sphere emitters across Lambert, Traditional, and PBR",
    },
    {
        .id = GEOM_DEMO_LIGHTING_ENVIRONMENT,
        .category = GEOM_CAT_LIGHTING,
        .slug = "lighting-environment",
        .category_name = "Lighting",
        .title = "Image-Based Environmental Lighting",
        .summary = "Uniform, procedural sky, HDR panorama, and cubemap IBL with shadowed spotlight",
    },
    {
        .id = GEOM_DEMO_LIGHTING_SCENE,
        .category = GEOM_CAT_LIGHTING,
        .slug = "lighting-scene",
        .category_name = "Lighting",
        .title = "Scene-Scoped Lights & Shared Materials",
        .summary = "Scene light types, attenuation, spot falloff, shared vs occurrence material variants",
    },
    {
        .id = GEOM_DEMO_SHADOWS,
        .category = GEOM_CAT_SHADOWS,
        .slug = "shadows",
        .category_name = "Shadows",
        .title = "Cascaded, Omnidirectional & Spot Shadows",
        .summary = "Directional cascades, 6-face point & spot shadows, PCF, bias, caching, and atlas view",
    },
};

static const char *const category_labels[GEOM_CATEGORY_COUNT] = {
    "Geometry", "Normals", "Materials", "Lighting", "Shadows",
};

static const sulfur_graphics_color bg_color = {.050f, .068f, .102f, 1.f};
static const sulfur_graphics_color header_bg = {.078f, .108f, .156f, 1.f};
static const sulfur_graphics_color divider_color = {.16f, .23f, .32f, 1.f};
static const sulfur_graphics_color title_ink = {.93f, .96f, 1.f, 1.f};
static const sulfur_graphics_color subtitle_ink = {.64f, .76f, .88f, 1.f};
static const sulfur_graphics_color accent_ink = {.44f, .84f, .78f, 1.f};

static bool equals_ci(const char *a, const char *b)
{
    while (*a != '\0' && *b != '\0') {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return false;
        }
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

const geom_demo_entry *geom_manifest(size_t *count)
{
    if (count != NULL) {
        *count = GEOM_DEMO_COUNT;
    }
    return manifest;
}

const char *geom_category_label(geom_category cat)
{
    return (unsigned)cat < GEOM_CATEGORY_COUNT ? category_labels[cat] : "Geometry";
}

geom_demo_id geom_first_demo_in_category(geom_category cat)
{
    for (size_t i = 0U; i < GEOM_DEMO_COUNT; ++i) {
        if (manifest[i].category == cat) {
            return manifest[i].id;
        }
    }
    return GEOM_DEMO_PRIMITIVES;
}

bool geom_find_demo(const char *name, geom_demo_id *out)
{
    if (name == NULL || out == NULL) {
        return false;
    }
    for (size_t i = 0U; i < GEOM_DEMO_COUNT; ++i) {
        if (equals_ci(name, manifest[i].slug)) {
            *out = manifest[i].id;
            return true;
        }
    }
    if (equals_ci(name, "mesh") || equals_ci(name, "geometry")) {
        *out = GEOM_DEMO_MESH_CONSTRUCTION;
        return true;
    }
    if (equals_ci(name, "traditional")) {
        *out = GEOM_DEMO_MATERIALS_TRADITIONAL;
        return true;
    }
    if (equals_ci(name, "pbr") || equals_ci(name, "materials")) {
        *out = GEOM_DEMO_MATERIALS_PBR;
        return true;
    }
    if (equals_ci(name, "area")) {
        *out = GEOM_DEMO_LIGHTING_AREA;
        return true;
    }
    if (equals_ci(name, "environment")) {
        *out = GEOM_DEMO_LIGHTING_ENVIRONMENT;
        return true;
    }
    if (equals_ci(name, "scene")) {
        *out = GEOM_DEMO_LIGHTING_SCENE;
        return true;
    }
    return false;
}

void geom_print_usage(FILE *stream)
{
    fputs("Usage: geometry [OPTIONS]\n"
          "\n"
          "Options:\n"
          "  --help             Show this help message and exit\n"
          "  --list             List all geometry, normal, material, lighting, and shadow demos\n"
          "  --demo NAME        Select initial demonstration by slug\n"
          "  --frames N         Render N frames and exit\n"
          "  --headless         Render offscreen with Vulkan without opening a window\n"
          "  --panorama FILE    Load an external HDR/LDR panorama in lighting-environment\n"
          "  --traditional      Shortcut for --demo materials-traditional\n"
          "  --area             Shortcut for --demo lighting-area\n"
          "  --environment      Shortcut for --demo lighting-environment\n"
          "  --scene            Shortcut for --demo lighting-scene\n",
          stream);
}

void geom_print_list(FILE *stream)
{
    for (size_t i = 0U; i < GEOM_DEMO_COUNT; ++i) {
        fprintf(stream, "%-22s [%-9s] %s - %s\n",
            manifest[i].slug, manifest[i].category_name,
            manifest[i].title, manifest[i].summary);
    }
}

int geom_parse_args(int argc, char **argv, geom_cli_options *options, FILE *out, FILE *err)
{
    *options = (geom_cli_options){.initial_demo = GEOM_DEMO_PRIMITIVES};
    bool explicit_window = false;

    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            options->help = true;
            geom_print_usage(out);
            return 0;
        }
        if (strcmp(arg, "--list") == 0) {
            options->list = true;
            geom_print_list(out);
            return 0;
        }
        if (strcmp(arg, "--headless") == 0) {
            options->headless = true;
            continue;
        }
        if (strcmp(arg, "--window") == 0) {
            explicit_window = true;
            continue;
        }
        if (strcmp(arg, "--once") == 0) {
            options->max_frames = 1U;
            continue;
        }
        if (strcmp(arg, "--traditional") == 0) {
            if (!options->demo_specified) {
                options->initial_demo = GEOM_DEMO_MATERIALS_TRADITIONAL;
            }
            continue;
        }
        if (strcmp(arg, "--area") == 0) {
            if (!options->demo_specified) {
                options->initial_demo = GEOM_DEMO_LIGHTING_AREA;
            }
            continue;
        }
        if (strcmp(arg, "--environment") == 0) {
            if (!options->demo_specified) {
                options->initial_demo = GEOM_DEMO_LIGHTING_ENVIRONMENT;
            }
            continue;
        }
        if (strcmp(arg, "--scene") == 0) {
            if (!options->demo_specified) {
                options->initial_demo = GEOM_DEMO_LIGHTING_SCENE;
            }
            continue;
        }
        if (strcmp(arg, "--panorama") == 0 || strncmp(arg, "--panorama=", 11U) == 0) {
            const char *val = arg[10] == '=' ? arg + 11 : (i + 1 < argc ? argv[++i] : NULL);
            if (val == NULL || val[0] == '\0') {
                fputs("Missing file path for --panorama\n", err);
                return 2;
            }
            options->panorama_path = val;
            if (!options->demo_specified) {
                options->initial_demo = GEOM_DEMO_LIGHTING_ENVIRONMENT;
            }
            continue;
        }
        if (strcmp(arg, "--demo") == 0 || strncmp(arg, "--demo=", 7U) == 0) {
            const char *val = arg[6] == '=' ? arg + 7 : (i + 1 < argc ? argv[++i] : NULL);
            if (val == NULL || !geom_find_demo(val, &options->initial_demo)) {
                fprintf(err, "Unknown demonstration: %s\n", val != NULL ? val : "(missing)");
                geom_print_list(err);
                return 2;
            }
            options->demo_specified = true;
            continue;
        }
        if (strcmp(arg, "--frames") == 0 || strncmp(arg, "--frames=", 9U) == 0) {
            const char *val = arg[8] == '=' ? arg + 9 : (i + 1 < argc ? argv[++i] : NULL);
            if (val == NULL || !sulfur_example_parse_frames(val, &options->max_frames)) {
                fputs("Invalid frame count\n", err);
                return 2;
            }
            continue;
        }
        geom_print_usage(err);
        return 2;
    }

    if (explicit_window && options->headless) {
        fputs("Cannot combine --window and --headless\n", err);
        return 2;
    }
    if (options->headless && options->max_frames == 0U) {
        options->max_frames = 1U;
    }
    return 0;
}

static sulfur_status release_exclusive_demos(geom_gallery *gallery)
{
    if (gallery->pane != NULL) {
        (void)sulfur_pane_invalidate(gallery->pane);
    }
    if (gallery->offscreen != NULL) {
        const sulfur_status wait = sulfur_graphics_target_wait(gallery->offscreen);
        if (wait != SULFUR_STATUS_SUCCESS) {
            return wait;
        }
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (gallery->primitives.active) {
        const sulfur_status end = geom_primitives_destroy(&gallery->primitives);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (gallery->construction.active) {
        const sulfur_status end = geom_construction_destroy(&gallery->construction);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (gallery->normals.active) {
        const sulfur_status end = geom_normals_destroy(&gallery->normals);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (gallery->materials.active) {
        const sulfur_status end = geom_materials_destroy(&gallery->materials);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (gallery->env.active) {
        const sulfur_status end = geom_env_destroy(&gallery->env);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (gallery->scene_lighting.active) {
        const sulfur_status end = geom_scene_lighting_destroy(&gallery->scene_lighting);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (gallery->shadows.active) {
        const sulfur_status end = geom_shadows_destroy(&gallery->shadows);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    return status;
}

static sulfur_status config_slider(sulfur_ui_slider *slider, bool visible,
    double min_val, double max_val, double step_val, double current_val)
{
    sulfur_status status = sulfur_ui_control_set_visible(sulfur_ui_slider_control(slider), visible);
    if (!visible || status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_ui_slider_set_range(slider, min_val, max_val);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_step(slider, step_val);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const double clamped = fmin(max_val, fmax(min_val, current_val));
        status = sulfur_ui_slider_set_value(slider, clamped, false);
    }
    return status;
}

static sulfur_status config_button(sulfur_ui_button *btn, bool visible, const char *text)
{
    sulfur_status status = sulfur_ui_button_set_visible(btn, visible);
    if (visible && status == SULFUR_STATUS_SUCCESS && text != NULL) {
        status = sulfur_ui_button_set_text(btn, text);
    }
    return status;
}

static sulfur_status config_check(sulfur_ui_checkbox *chk, bool visible,
    const char *text, bool checked)
{
    sulfur_status status = sulfur_ui_control_set_visible(sulfur_ui_checkbox_control(chk), visible);
    if (visible && status == SULFUR_STATUS_SUCCESS && text != NULL) {
        status = sulfur_ui_checkbox_set_text(chk, text);
    }
    if (visible && status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_value(chk,
            checked ? SULFUR_UI_CHECKBOX_CHECKED : SULFUR_UI_CHECKBOX_UNCHECKED, false);
    }
    return status;
}

static void update_subtitle_and_labels(geom_gallery *g)
{
    static const char *const shapes[3] = {"Sphere", "Torus", "Box"};
    static const char *const tones[3] = {"None", "Reinhard", "ACES"};
    static const char *const env_names[4] = {"Uniform", "Procedural", "Panorama", "Cubemap"};
    static const char *const env_maps[3] = {"Radiance", "Irradiance", "Specular"};
    static const char *const scene_lights[8] = {
        "Ambient", "Directional", "Point", "Spot", "Rect", "Disk", "Sphere", "Environment",
    };
    static const char *const attens[6] = {
        "InvSq", "Const", "InvLin", "InvCub", "Poly", "Smooth",
    };
    static const char *const policies[3] = {"EveryFrame", "Invalidated", "Manual"};

    g->slider_a_label[0] = '\0';
    g->slider_b_label[0] = '\0';

    switch (g->selected) {
    case GEOM_DEMO_PRIMITIVES: {
        static const char *const modes[3] = {"PBR", "Traditional", "Normals"};
        snprintf(g->slider_a_label, sizeof(g->slider_a_label),
            "Roughness %.2f", (double)g->primitives.roughness);
        snprintf(g->slider_b_label, sizeof(g->slider_b_label),
            "Yaw %+.2f", (double)g->yaw);
        snprintf(g->subtitle, sizeof(g->subtitle),
            "11 spatial primitives + non-indexed/indexed · Mode: %s · Keys: WASD orbit, Space pause",
            modes[g->primitives.shading_mode % 3U]);
        break;
    }
    case GEOM_DEMO_MESH_CONSTRUCTION:
        snprintf(g->slider_a_label, sizeof(g->slider_a_label),
            "Key Light %.2f", (double)g->construction.key_intensity);
        snprintf(g->slider_b_label, sizeof(g->slider_b_label),
            "Yaw %+.2f", (double)g->yaw);
        snprintf(g->subtitle, sizeof(g->subtitle),
            "Shared GPU image table · %s · Maps %s · Keys: WASD orbit, Space pause",
            g->construction.unlit ? "Unlit" : "Lit",
            g->construction.disable_color_maps ? "off" : "on");
        break;
    case GEOM_DEMO_NORMALS:
        snprintf(g->slider_a_label, sizeof(g->slider_a_label),
            "Stretch X %.2f", (double)g->normals.stretch_x);
        snprintf(g->slider_b_label, sizeof(g->slider_b_label),
            "Angle %+.2f", (double)g->normals.rotation_offset);
        snprintf(g->subtitle, sizeof(g->subtitle),
            "World-space normals (%s) · Buffered pane #9 · Vectors %s",
            g->normals.lit_mode ? "Lit shading" : "RGB directions",
            g->normals.show_vectors ? "visible" : "hidden");
        break;
    case GEOM_DEMO_MATERIALS_TRADITIONAL:
        snprintf(g->slider_a_label, sizeof(g->slider_a_label),
            "Outer %.0f deg", (double)(g->materials.spot_outer * 180.f / SULFUR_MATH_PI_F32));
        snprintf(g->slider_b_label, sizeof(g->slider_b_label),
            "Range %.2f", (double)g->materials.spot_range);
        snprintf(g->subtitle, sizeof(g->subtitle),
            "Shape: %s · Spot cone %.0f/%.0f deg · Keys: WASD orbit, Up/Dn/L/R cone, [/] range",
            shapes[g->materials.shape_index % 3U],
            (double)(fminf(g->materials.spot_inner, g->materials.spot_outer) *
                180.f / SULFUR_MATH_PI_F32),
            (double)(g->materials.spot_outer * 180.f / SULFUR_MATH_PI_F32));
        break;
    case GEOM_DEMO_MATERIALS_PBR:
        snprintf(g->slider_a_label, sizeof(g->slider_a_label),
            "Rough %+.2f", (double)g->materials.roughness_bias);
        snprintf(g->slider_b_label, sizeof(g->slider_b_label),
            "Metal %+.2f", (double)g->materials.metallic_bias);
        snprintf(g->subtitle, sizeof(g->subtitle),
            "Shape: %s · Tone: %s · Exposure %+.2f EV · %s · Keys: WASD orbit, -/= EV, T tone",
            shapes[g->materials.shape_index % 3U],
            tones[g->materials.tone_map % 3U],
            (double)g->materials.exposure,
            g->materials.fill_lights ? "All lights" : "Key light");
        break;
    case GEOM_DEMO_LIGHTING_AREA: {
        static const uint32_t sq[4] = {4U, 16U, 64U, 256U};
        snprintf(g->slider_a_label, sizeof(g->slider_a_label),
            "Size %.2f", (double)g->area.dimension);
        snprintf(g->slider_b_label, sizeof(g->slider_b_label),
            "Radiance %.2f", (double)g->area.radiance);
        snprintf(g->subtitle, sizeof(g->subtitle),
            "%u samples · Shape: %s · %s · Keys: Arrows move, Q/Z rotate, R/F rough, M/N metal",
            sq[g->area.sample_index % 4U],
            shapes[g->area.shape_index % 3U],
            g->area.two_sided ? "Two-sided" : "One-sided");
        break;
    }
    case GEOM_DEMO_LIGHTING_ENVIRONMENT:
        snprintf(g->slider_a_label, sizeof(g->slider_a_label),
            "Angle %+.2f", (double)g->env.angle);
        snprintf(g->slider_b_label, sizeof(g->slider_b_label),
            "Intensity %.2f", (double)g->env.intensity);
        snprintf(g->subtitle, sizeof(g->subtitle),
            "Env: %s · Preview: %s · %+.2f EV (%s) · Keys: 1/2 diff, 3/4 spec, -/= EV, T tone",
            env_names[g->env.env_index % 4U],
            env_maps[g->env.preview_map % 3U],
            (double)g->env.exposure,
            tones[g->env.tone_map % 3U]);
        break;
    case GEOM_DEMO_LIGHTING_SCENE:
        snprintf(g->slider_a_label, sizeof(g->slider_a_label),
            "Intensity %.2f", (double)g->scene_lighting.intensity);
        snprintf(g->slider_b_label, sizeof(g->slider_b_label),
            "Light X %+.2f", (double)g->scene_lighting.light_x);
        snprintf(g->subtitle, sizeof(g->subtitle),
            "Scene light: %s · Falloff: %s · Keys: C hue, H shine, O opacity, L emission",
            scene_lights[g->scene_lighting.light_selection % 8U],
            attens[g->scene_lighting.attenuation % 6U]);
        break;
    case GEOM_DEMO_SHADOWS:
        snprintf(g->slider_a_label, sizeof(g->slider_a_label),
            "Cascades %u", g->shadows.cascades);
        snprintf(g->slider_b_label, sizeof(g->slider_b_label),
            "Bias %.4f", (double)g->shadows.depth_bias);
        snprintf(g->subtitle, sizeof(g->subtitle),
            "%u px · %s r%u · %s · Keys: 1/2/3 lights, R res, F filter, C casc, U/I cache, A atlas",
            g->shadows.resolution,
            g->shadows.radius == 0U ? "Hard" : "PCF",
            g->shadows.radius,
            policies[g->shadows.update % 3U]);
        break;
    }
}

static sulfur_status sync_ui_controls(geom_gallery *g)
{
    if (g->ui == NULL) {
        update_subtitle_and_labels(g);
        return SULFUR_STATUS_SUCCESS;
    }
    g->suppress_ui_events = true;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const geom_category active_cat = manifest[g->selected].category;
    for (size_t c = 0U; c < GEOM_CATEGORY_COUNT && status == SULFUR_STATUS_SUCCESS; ++c) {
        status = sulfur_ui_button_set_selected(g->category_buttons[c], c == (size_t)active_cat);
    }

    static const char *const shape_btns[3] = {"Shape: Sphere", "Shape: Torus", "Shape: Box"};
    static const char *const tone_btns[3] = {"Tone: None", "Tone: Reinhard", "Tone: ACES"};

    if (status == SULFUR_STATUS_SUCCESS) {
        switch (g->selected) {
        case GEOM_DEMO_PRIMITIVES: {
            static const char *const m[3] = {"Mode: PBR", "Mode: Trad", "Mode: Normals"};
            status = config_button(g->option_a_button, true, m[g->primitives.shading_mode % 3U]);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_button(g->option_b_button, false, NULL);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_slider(g->slider_a, true, .05, 1.0, .05, g->primitives.roughness);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_slider(g->slider_b, true, -3.14, 3.14, .05, g->yaw);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_check(g->check_a, true, "Pause", g->paused);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_check(g->check_b, false, NULL, false);
            }
            break;
        }
        case GEOM_DEMO_MESH_CONSTRUCTION:
            status = config_button(g->option_a_button, true,
                g->construction.unlit ? "Shading: Unlit" : "Shading: Lit");
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_button(g->option_b_button, true,
                    g->construction.disable_color_maps ? "Maps: Off" : "Maps: On");
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_slider(g->slider_a, true, .20, 3.0, .10,
                    g->construction.key_intensity);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_slider(g->slider_b, true, -3.14, 3.14, .05, g->yaw);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_check(g->check_a, true, "Pause", g->paused);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_check(g->check_b, false, NULL, false);
            }
            break;
        case GEOM_DEMO_NORMALS:
            status = config_button(g->option_a_button, true,
                g->normals.lit_mode ? "View: Lit" : "View: Normals");
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_button(g->option_b_button, false, NULL);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_slider(g->slider_a, true, .50, 1.80, .05, g->normals.stretch_x);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_slider(g->slider_b, true, -3.14, 3.14, .05,
                    g->normals.rotation_offset);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_check(g->check_a, true, "Vectors", g->normals.show_vectors);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_check(g->check_b, true, "Pause", g->paused);
            }
            break;
        case GEOM_DEMO_MATERIALS_TRADITIONAL:
            status = config_button(g->option_a_button, true,
                shape_btns[g->materials.shape_index % 3U]);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_button(g->option_b_button, false, NULL);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_slider(g->slider_a, true, .15, 1.05, .03, g->materials.spot_outer);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_slider(g->slider_b, true, 1.0, 5.0, .10, g->materials.spot_range);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_check(g->check_a, true, "Pause", g->paused);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_check(g->check_b, false, NULL, false);
            }
            break;
        case GEOM_DEMO_MATERIALS_PBR:
            status = config_button(g->option_a_button, true,
                shape_btns[g->materials.shape_index % 3U]);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_button(g->option_b_button, true,
                    tone_btns[g->materials.tone_map % 3U]);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_slider(g->slider_a, true, -.50, .70, .05,
                    g->materials.roughness_bias);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_slider(g->slider_b, true, -.50, .70, .05,
                    g->materials.metallic_bias);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_check(g->check_a, true, "Fill Lights", g->materials.fill_lights);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_check(g->check_b, true, "Pause", g->paused);
            }
            break;
        case GEOM_DEMO_LIGHTING_AREA: {
            static const char *const s_btns[4] = {
                "Samples: 4", "Samples: 16", "Samples: 64", "Samples: 256",
            };
            status = config_button(g->option_a_button, true, s_btns[g->area.sample_index % 4U]);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_button(g->option_b_button, true,
                    shape_btns[g->area.shape_index % 3U]);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_slider(g->slider_a, true, .20, 3.0, .10, g->area.dimension);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_slider(g->slider_b, true, .20, 4.0, .10, g->area.radiance);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_check(g->check_a, true, "Emitters", g->area.show_emitters);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_check(g->check_b, true, "Two-Sided", g->area.two_sided);
            }
            break;
        }
        case GEOM_DEMO_LIGHTING_ENVIRONMENT: {
            static const char *const e_btns[4] = {
                "Env: Uniform", "Env: Sky", "Env: Panorama", "Env: Cubemap",
            };
            static const char *const m_btns[3] = {
                "Map: Radiance", "Map: Irrad", "Map: Specular",
            };
            status = config_button(g->option_a_button, true, e_btns[g->env.env_index % 4U]);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_button(g->option_b_button, true, m_btns[g->env.preview_map % 3U]);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_slider(g->slider_a, true, -3.14, 3.14, .05, g->env.angle);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_slider(g->slider_b, true, .10, 3.50, .10, g->env.intensity);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_check(g->check_a, true, "Sky Bg", g->env.background);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_check(g->check_b, true, "Spot", g->env.direct_spot);
            }
            break;
        }
        case GEOM_DEMO_LIGHTING_SCENE: {
            static const char *const l_btns[8] = {
                "Light: Ambient", "Light: Dir", "Light: Point", "Light: Spot",
                "Light: Rect", "Light: Disk", "Light: Sphere", "Light: Env",
            };
            static const char *const a_btns[6] = {
                "Atten: InvSq", "Atten: Const", "Atten: InvLin",
                "Atten: InvCub", "Atten: Poly", "Atten: Smooth",
            };
            status = config_button(g->option_a_button, true,
                l_btns[g->scene_lighting.light_selection % 8U]);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_button(g->option_b_button, true,
                    a_btns[g->scene_lighting.attenuation % 6U]);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_slider(g->slider_a, true, .20, 6.0, .15,
                    g->scene_lighting.intensity);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_slider(g->slider_b, true, -2.0, 2.0, .10,
                    g->scene_lighting.light_x);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_check(g->check_a, true, "Override", g->scene_lighting.independent);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_check(g->check_b, true, "Sky Bg", g->scene_lighting.background);
            }
            break;
        }
        case GEOM_DEMO_SHADOWS: {
            static const char *const lp_btns[4] = {
                "Lights: All 3", "Light: Sun", "Light: Point", "Light: Spot",
            };
            static const char *const qp_btns[4] = {
                "PCF r1 · 256", "PCF r3 · 512", "Hard · 128", "Manual Cache",
            };
            status = config_button(g->option_a_button, true,
                lp_btns[g->shadows.light_preset % 4U]);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_button(g->option_b_button, true,
                    qp_btns[g->shadows.quality_preset % 4U]);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_slider(g->slider_a, true, 1.0, 4.0, 1.0,
                    (double)g->shadows.cascades);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_slider(g->slider_b, true, 0.0, .01, .0005,
                    g->shadows.depth_bias);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_check(g->check_a, true, "Atlas", g->shadows.atlas_visible);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = config_check(g->check_b, true, "Pause", g->paused);
            }
            break;
        }
        }
    }
    g->suppress_ui_events = false;
    update_subtitle_and_labels(g);
    return status;
}

static sulfur_status layout_ui_controls(geom_gallery *g, double width, double height)
{
    sulfur_status status = sulfur_ui_set_region(g->ui, g->window_id, 0.0, 0.0, width, height);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_set_bounds(g->prev_button,
            (sulfur_ui_rect){18.0, 54.0, 42.0, 30.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_set_bounds(g->next_button,
            (sulfur_ui_rect){66.0, 54.0, 42.0, 30.0});
    }
    static const double cat_w[GEOM_CATEGORY_COUNT] = {104.0, 98.0, 104.0, 98.0, 98.0};
    double cx = 120.0;
    for (size_t i = 0U; i < GEOM_CATEGORY_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_ui_button_set_bounds(g->category_buttons[i],
            (sulfur_ui_rect){cx, 54.0, cat_w[i], 30.0});
        cx += cat_w[i] + 6.0;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_set_bounds(g->reset_button,
            (sulfur_ui_rect){width - 108.0, 54.0, 90.0, 30.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_set_bounds(g->option_a_button,
            (sulfur_ui_rect){18.0, 104.0, 148.0, 30.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_set_bounds(g->option_b_button,
            (sulfur_ui_rect){172.0, 104.0, 148.0, 30.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_bounds(sulfur_ui_slider_control(g->slider_a),
            (sulfur_ui_rect){330.0, 105.0, 144.0, 28.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_bounds(sulfur_ui_slider_control(g->slider_b),
            (sulfur_ui_rect){484.0, 105.0, 144.0, 28.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_bounds(sulfur_ui_checkbox_control(g->check_a),
            (sulfur_ui_rect){638.0, 104.0, 104.0, 30.0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_bounds(sulfur_ui_checkbox_control(g->check_b),
            (sulfur_ui_rect){746.0, 104.0, 98.0, 30.0});
    }
    return status;
}

sulfur_status geom_gallery_select(geom_gallery *gallery, geom_demo_id next)
{
    if ((unsigned)next >= GEOM_DEMO_COUNT) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const bool had_active = gallery->shared.initialized;
    sulfur_status status = release_exclusive_demos(gallery);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = geom_shared_init(gallery->graphics, &gallery->shared);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    gallery->selected = next;
    switch (next) {
    case GEOM_DEMO_PRIMITIVES:
        status = geom_primitives_prepare(gallery->graphics, &gallery->primitives);
        break;
    case GEOM_DEMO_MESH_CONSTRUCTION:
        status = geom_construction_prepare(gallery->graphics, &gallery->construction);
        break;
    case GEOM_DEMO_NORMALS:
        status = geom_normals_prepare(gallery->graphics, gallery->window, gallery->headless,
            (uint32_t)gallery->width, (uint32_t)gallery->height, &gallery->normals);
        break;
    case GEOM_DEMO_MATERIALS_TRADITIONAL:
        status = geom_materials_prepare(gallery->graphics, false, gallery->headless,
            &gallery->materials);
        break;
    case GEOM_DEMO_MATERIALS_PBR:
        status = geom_materials_prepare(gallery->graphics, true, gallery->headless,
            &gallery->materials);
        break;
    case GEOM_DEMO_LIGHTING_AREA:
        geom_area_init_defaults(&gallery->area);
        break;
    case GEOM_DEMO_LIGHTING_ENVIRONMENT:
        status = geom_env_prepare(gallery->graphics,
            gallery->has_panorama ? gallery->panorama_resolved : NULL, &gallery->env);
        break;
    case GEOM_DEMO_LIGHTING_SCENE:
        status = geom_scene_lighting_prepare(gallery->graphics, &gallery->scene_lighting);
        break;
    case GEOM_DEMO_SHADOWS:
        geom_shadows_init_defaults(&gallery->shadows);
        status = geom_shadows_prepare(gallery->graphics, &gallery->shadows);
        break;
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        status = sync_ui_controls(gallery);
    }
    if (status == SULFUR_STATUS_SUCCESS && had_active) {
        ++gallery->switch_count;
    }
    gallery->redraw = true;
    return status;
}

static void apply_shadow_presets(geom_shadows_demo *s, bool update_lights, bool update_quality)
{
    if (update_lights) {
        const uint32_t lp = s->light_preset % 4U;
        s->lights[0] = (lp == 0U || lp == 1U);
        s->lights[1] = (lp == 0U || lp == 2U);
        s->lights[2] = (lp == 0U || lp == 3U);
    }
    if (update_quality) {
        const uint32_t qp = s->quality_preset % 4U;
        if (qp == 0U) {
            s->resolution = 256U;
            s->radius = 1U;
            s->update = SULFUR_GRAPHICS_SHADOW_WHEN_INVALIDATED;
        } else if (qp == 1U) {
            s->resolution = 512U;
            s->radius = 3U;
            s->update = SULFUR_GRAPHICS_SHADOW_EVERY_FRAME;
        } else if (qp == 2U) {
            s->resolution = 128U;
            s->radius = 0U;
            s->update = SULFUR_GRAPHICS_SHADOW_EVERY_FRAME;
        } else {
            s->resolution = 256U;
            s->radius = 2U;
            s->update = SULFUR_GRAPHICS_SHADOW_MANUAL;
            s->invalidate = true;
        }
    }
}

static sulfur_event_flow on_ui_activated(const void *payload, void *user)
{
    const sulfur_ui_event *event = payload;
    geom_gallery *g = user;
    if (g->suppress_ui_events || event->kind != SULFUR_UI_ACTIVATED ||
        g->pending_status != SULFUR_STATUS_SUCCESS) {
        return SULFUR_EVENT_CONTINUE;
    }

    if (event->control_id == sulfur_ui_control_id(sulfur_ui_button_control(g->prev_button))) {
        const geom_demo_id prev = (geom_demo_id)(
            ((unsigned)g->selected + GEOM_DEMO_COUNT - 1U) % GEOM_DEMO_COUNT);
        g->pending_status = geom_gallery_select(g, prev);
        return SULFUR_EVENT_CONTINUE;
    }
    if (event->control_id == sulfur_ui_control_id(sulfur_ui_button_control(g->next_button))) {
        const geom_demo_id next = (geom_demo_id)(
            ((unsigned)g->selected + 1U) % GEOM_DEMO_COUNT);
        g->pending_status = geom_gallery_select(g, next);
        return SULFUR_EVENT_CONTINUE;
    }
    for (size_t c = 0U; c < GEOM_CATEGORY_COUNT; ++c) {
        if (event->control_id ==
            sulfur_ui_control_id(sulfur_ui_button_control(g->category_buttons[c]))) {
            g->pending_status = geom_gallery_select(g,
                geom_first_demo_in_category((geom_category)c));
            return SULFUR_EVENT_CONTINUE;
        }
    }
    if (event->control_id == sulfur_ui_control_id(sulfur_ui_button_control(g->reset_button))) {
        g->yaw = 0.f;
        g->pitch = 0.f;
        g->paused = false;
        g->pending_status = geom_gallery_select(g, g->selected);
        return SULFUR_EVENT_CONTINUE;
    }
    if (event->control_id == sulfur_ui_control_id(sulfur_ui_button_control(g->option_a_button))) {
        switch (g->selected) {
        case GEOM_DEMO_PRIMITIVES:
            g->primitives.shading_mode = (g->primitives.shading_mode + 1U) % 3U;
            break;
        case GEOM_DEMO_MESH_CONSTRUCTION:
            g->construction.unlit = !g->construction.unlit;
            break;
        case GEOM_DEMO_NORMALS:
            g->normals.lit_mode = !g->normals.lit_mode;
            break;
        case GEOM_DEMO_MATERIALS_TRADITIONAL:
        case GEOM_DEMO_MATERIALS_PBR:
            g->materials.shape_index = (g->materials.shape_index + 1U) % GEOM_SHARED_SHAPES;
            break;
        case GEOM_DEMO_LIGHTING_AREA:
            g->area.sample_index = (g->area.sample_index + 1U) % 4U;
            break;
        case GEOM_DEMO_LIGHTING_ENVIRONMENT:
            g->env.env_index = (g->env.env_index + 1U) % 4U;
            break;
        case GEOM_DEMO_LIGHTING_SCENE:
            g->scene_lighting.light_selection = (g->scene_lighting.light_selection + 1U) % 8U;
            g->scene_lighting.dirty = true;
            break;
        case GEOM_DEMO_SHADOWS:
            g->shadows.light_preset = (g->shadows.light_preset + 1U) % 4U;
            apply_shadow_presets(&g->shadows, true, false);
            break;
        }
        g->pending_status = sync_ui_controls(g);
        g->redraw = true;
        return SULFUR_EVENT_CONTINUE;
    }
    if (event->control_id == sulfur_ui_control_id(sulfur_ui_button_control(g->option_b_button))) {
        switch (g->selected) {
        case GEOM_DEMO_MESH_CONSTRUCTION:
            g->construction.disable_color_maps = !g->construction.disable_color_maps;
            break;
        case GEOM_DEMO_MATERIALS_PBR:
            g->materials.tone_map =
                (sulfur_graphics_tone_map)((g->materials.tone_map + 1U) % 3U);
            break;
        case GEOM_DEMO_LIGHTING_AREA:
            g->area.shape_index = (g->area.shape_index + 1U) % GEOM_SHARED_SHAPES;
            break;
        case GEOM_DEMO_LIGHTING_ENVIRONMENT:
            g->env.preview_map = (g->env.preview_map + 1U) % 3U;
            break;
        case GEOM_DEMO_LIGHTING_SCENE:
            g->scene_lighting.attenuation = (g->scene_lighting.attenuation + 1U) % 6U;
            g->scene_lighting.dirty = true;
            break;
        case GEOM_DEMO_SHADOWS:
            g->shadows.quality_preset = (g->shadows.quality_preset + 1U) % 4U;
            apply_shadow_presets(&g->shadows, false, true);
            break;
        default:
            break;
        }
        g->pending_status = sync_ui_controls(g);
        g->redraw = true;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow on_checkbox_changed(const void *payload, void *user)
{
    const sulfur_ui_checkbox_event *event = payload;
    geom_gallery *g = user;
    if (g->suppress_ui_events) {
        return SULFUR_EVENT_CONTINUE;
    }
    const bool checked = (event->value == SULFUR_UI_CHECKBOX_CHECKED);
    if (event->control_id == sulfur_ui_control_id(sulfur_ui_checkbox_control(g->check_a))) {
        switch (g->selected) {
        case GEOM_DEMO_PRIMITIVES:
        case GEOM_DEMO_MESH_CONSTRUCTION:
        case GEOM_DEMO_MATERIALS_TRADITIONAL:
            g->paused = checked;
            break;
        case GEOM_DEMO_NORMALS:
            g->normals.show_vectors = checked;
            break;
        case GEOM_DEMO_MATERIALS_PBR:
            g->materials.fill_lights = checked;
            break;
        case GEOM_DEMO_LIGHTING_AREA:
            g->area.show_emitters = checked;
            break;
        case GEOM_DEMO_LIGHTING_ENVIRONMENT:
            g->env.background = checked;
            break;
        case GEOM_DEMO_LIGHTING_SCENE:
            g->scene_lighting.independent = checked;
            g->scene_lighting.dirty = true;
            break;
        case GEOM_DEMO_SHADOWS:
            g->shadows.atlas_visible = checked;
            break;
        }
    } else if (event->control_id ==
        sulfur_ui_control_id(sulfur_ui_checkbox_control(g->check_b))) {
        switch (g->selected) {
        case GEOM_DEMO_NORMALS:
        case GEOM_DEMO_MATERIALS_PBR:
        case GEOM_DEMO_SHADOWS:
            g->paused = checked;
            break;
        case GEOM_DEMO_LIGHTING_AREA:
            g->area.two_sided = checked;
            break;
        case GEOM_DEMO_LIGHTING_ENVIRONMENT:
            g->env.direct_spot = checked;
            break;
        case GEOM_DEMO_LIGHTING_SCENE:
            g->scene_lighting.background = checked;
            g->scene_lighting.dirty = true;
            break;
        default:
            break;
        }
    }
    update_subtitle_and_labels(g);
    g->redraw = true;
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow on_slider_changed(const void *payload, void *user)
{
    const sulfur_ui_slider_event *event = payload;
    geom_gallery *g = user;
    if (g->suppress_ui_events) {
        return SULFUR_EVENT_CONTINUE;
    }
    const float v = (float)event->value;
    if (event->control_id == sulfur_ui_control_id(sulfur_ui_slider_control(g->slider_a))) {
        switch (g->selected) {
        case GEOM_DEMO_PRIMITIVES: g->primitives.roughness = v; break;
        case GEOM_DEMO_MESH_CONSTRUCTION: g->construction.key_intensity = v; break;
        case GEOM_DEMO_NORMALS: g->normals.stretch_x = v; break;
        case GEOM_DEMO_MATERIALS_TRADITIONAL: g->materials.spot_outer = v; break;
        case GEOM_DEMO_MATERIALS_PBR: g->materials.roughness_bias = v; break;
        case GEOM_DEMO_LIGHTING_AREA: g->area.dimension = v; break;
        case GEOM_DEMO_LIGHTING_ENVIRONMENT: g->env.angle = v; break;
        case GEOM_DEMO_LIGHTING_SCENE:
            g->scene_lighting.intensity = v;
            g->scene_lighting.dirty = true;
            break;
        case GEOM_DEMO_SHADOWS:
            g->shadows.cascades = (uint32_t)(v + .5f);
            break;
        }
    } else if (event->control_id ==
        sulfur_ui_control_id(sulfur_ui_slider_control(g->slider_b))) {
        switch (g->selected) {
        case GEOM_DEMO_PRIMITIVES:
        case GEOM_DEMO_MESH_CONSTRUCTION:
            g->yaw = v;
            break;
        case GEOM_DEMO_NORMALS:
            g->normals.rotation_offset = v;
            break;
        case GEOM_DEMO_MATERIALS_TRADITIONAL:
            g->materials.spot_range = v;
            break;
        case GEOM_DEMO_MATERIALS_PBR:
            g->materials.metallic_bias = v;
            break;
        case GEOM_DEMO_LIGHTING_AREA:
            g->area.radiance = v;
            break;
        case GEOM_DEMO_LIGHTING_ENVIRONMENT:
            g->env.intensity = v;
            break;
        case GEOM_DEMO_LIGHTING_SCENE:
            g->scene_lighting.light_x = v;
            g->scene_lighting.dirty = true;
            break;
        case GEOM_DEMO_SHADOWS:
            g->shadows.depth_bias = v;
            break;
        }
    }
    update_subtitle_and_labels(g);
    g->redraw = true;
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow on_key_input(const void *payload, void *user)
{
    const sulfur_input_event *event = payload;
    geom_gallery *g = user;
    if (event->window_id != g->window_id ||
        (event->kind != SULFUR_INPUT_KEY_PRESSED && event->kind != SULFUR_INPUT_KEY_REPEATED)) {
        return SULFUR_EVENT_CONTINUE;
    }
    const bool pressed = (event->kind == SULFUR_INPUT_KEY_PRESSED);
    switch (event->control_index) {
    case KEY_A:
        if (g->selected != GEOM_DEMO_SHADOWS) {
            g->yaw = remainderf(g->yaw - .07f, 2.f * SULFUR_MATH_PI_F32);
        } else if (pressed) {
            g->shadows.atlas_visible = !g->shadows.atlas_visible;
        }
        break;
    case KEY_D:
        g->yaw = remainderf(g->yaw + .07f, 2.f * SULFUR_MATH_PI_F32);
        break;
    case KEY_W:
        if (g->selected == GEOM_DEMO_SHADOWS) {
            g->shadows.normal_bias = fminf(.25f, g->shadows.normal_bias + .005f);
        } else {
            g->pitch = fminf(1.2f, g->pitch + .07f);
        }
        break;
    case KEY_S:
        if (g->selected == GEOM_DEMO_SHADOWS && pressed) {
            g->shadows.shadows_enabled = !g->shadows.shadows_enabled;
        } else {
            g->pitch = fmaxf(-1.2f, g->pitch - .07f);
        }
        break;
    case KEY_MINUS:
        if (g->selected == GEOM_DEMO_SHADOWS) {
            g->shadows.depth_bias = fmaxf(0.f, g->shadows.depth_bias - .0002f);
        } else {
            g->materials.exposure = fmaxf(-8.f, g->materials.exposure - .25f);
            g->env.exposure = g->materials.exposure;
        }
        break;
    case KEY_EQUAL:
        if (g->selected == GEOM_DEMO_SHADOWS) {
            g->shadows.depth_bias = fminf(.02f, g->shadows.depth_bias + .0002f);
        } else {
            g->materials.exposure = fminf(8.f, g->materials.exposure + .25f);
            g->env.exposure = g->materials.exposure;
        }
        break;
    case KEY_T:
        if (pressed) {
            g->materials.tone_map =
                (sulfur_graphics_tone_map)((g->materials.tone_map + 1U) % 3U);
            g->env.tone_map = g->materials.tone_map;
        }
        break;
    case KEY_C:
        if (g->selected == GEOM_DEMO_LIGHTING_SCENE) {
            g->scene_lighting.hue += .32f;
            g->scene_lighting.dirty = true;
        } else if (g->selected == GEOM_DEMO_SHADOWS && pressed) {
            g->shadows.cascades = g->shadows.cascades % 4U + 1U;
        }
        break;
    case KEY_H:
        if (g->selected == GEOM_DEMO_LIGHTING_SCENE) {
            g->scene_lighting.shine = g->scene_lighting.shine > .89f ?
                .06f : g->scene_lighting.shine + .1f;
            g->scene_lighting.dirty = true;
        }
        break;
    case KEY_O:
        if (g->selected == GEOM_DEMO_LIGHTING_SCENE) {
            g->scene_lighting.opacity = g->scene_lighting.opacity <= .32f ?
                1.f : g->scene_lighting.opacity - .12f;
            g->scene_lighting.dirty = true;
        }
        break;
    case KEY_L:
        if (g->selected == GEOM_DEMO_LIGHTING_SCENE) {
            g->scene_lighting.emission = g->scene_lighting.emission >= 1.9f ?
                0.f : g->scene_lighting.emission + .2f;
            g->scene_lighting.dirty = true;
        } else if (pressed) {
            g->materials.fill_lights = !g->materials.fill_lights;
        }
        break;
    case KEY_1:
        if (g->selected == GEOM_DEMO_SHADOWS && pressed) {
            g->shadows.lights[0] = !g->shadows.lights[0];
        } else if (g->selected == GEOM_DEMO_LIGHTING_ENVIRONMENT) {
            g->env.diffuse_strength = fmaxf(0.f, g->env.diffuse_strength - .1f);
        }
        break;
    case KEY_2:
        if (g->selected == GEOM_DEMO_SHADOWS && pressed) {
            g->shadows.lights[1] = !g->shadows.lights[1];
        } else if (g->selected == GEOM_DEMO_LIGHTING_ENVIRONMENT) {
            g->env.diffuse_strength = fminf(4.f, g->env.diffuse_strength + .1f);
        }
        break;
    case KEY_3:
        if (g->selected == GEOM_DEMO_SHADOWS && pressed) {
            g->shadows.lights[2] = !g->shadows.lights[2];
        } else if (g->selected == GEOM_DEMO_LIGHTING_ENVIRONMENT) {
            g->env.specular_strength = fmaxf(0.f, g->env.specular_strength - .1f);
        }
        break;
    case KEY_4:
        if (g->selected == GEOM_DEMO_LIGHTING_ENVIRONMENT) {
            g->env.specular_strength = fminf(4.f, g->env.specular_strength + .1f);
        }
        break;
    case KEY_R:
        if (g->selected == GEOM_DEMO_SHADOWS && pressed) {
            g->shadows.resolution = g->shadows.resolution < 512U ?
                2U * g->shadows.resolution : 128U;
        } else {
            g->materials.roughness_bias = fminf(.72f, g->materials.roughness_bias + .05f);
            g->env.roughness_bias = g->materials.roughness_bias;
        }
        break;
    case KEY_F:
        if (g->selected == GEOM_DEMO_SHADOWS && pressed) {
            g->shadows.radius = (g->shadows.radius + 1U) % 5U;
        } else {
            g->materials.roughness_bias = fmaxf(-.50f, g->materials.roughness_bias - .05f);
            g->env.roughness_bias = g->materials.roughness_bias;
        }
        break;
    case KEY_U:
        if (g->selected == GEOM_DEMO_SHADOWS && pressed) {
            g->shadows.update = (sulfur_graphics_shadow_update)((g->shadows.update + 1U) % 3U);
        }
        break;
    case KEY_I:
        if (g->selected == GEOM_DEMO_SHADOWS && pressed) {
            g->shadows.invalidate = true;
        }
        break;
    case KEY_X:
        if (g->selected == GEOM_DEMO_SHADOWS && pressed) {
            g->shadows.cast_cube = !g->shadows.cast_cube;
        }
        break;
    case KEY_V:
        if (g->selected == GEOM_DEMO_SHADOWS && pressed) {
            g->shadows.receive_floor = !g->shadows.receive_floor;
        } else if (g->selected == GEOM_DEMO_LIGHTING_SCENE && pressed) {
            g->scene_lighting.falloff = (g->scene_lighting.falloff + 1U) % 3U;
            g->scene_lighting.dirty = true;
        }
        break;
    default:
        return SULFUR_EVENT_CONTINUE;
    }
    g->pending_status = sync_ui_controls(g);
    g->redraw = true;
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow on_window_changed(const void *payload, void *user)
{
    const sulfur_window_event *event = payload;
    geom_gallery *g = user;
    if (event->window == g->window) {
        g->redraw = true;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status draw_header_overlay(geom_gallery *g, sulfur_graphics_target *target)
{
    const float w = g->width;
    const float h = g->height;
    sulfur_status status = sulfur_graphics_set_orthographic(target, 0.f, w, 0.f, h);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rect(target, 0.f, 0.f, w, (float)GEOM_HEADER_HEIGHT - 4.f,
            header_bg);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rect(target, 0.f, (float)GEOM_HEADER_HEIGHT - 4.f, w, 1.f,
            divider_color);
    }
    char heading[192];
    snprintf(heading, sizeof(heading), "%u / %u · [%s] %s",
        (unsigned)g->selected + 1U, (unsigned)GEOM_DEMO_COUNT,
        manifest[g->selected].category_name, manifest[g->selected].title);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, heading, 18.f, 25.f, 19.5f, w - 160.f, title_ink);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, g->subtitle, 18.f, 45.f, 12.5f,
            w - 36.f, subtitle_ink);
    }
    if (status == SULFUR_STATUS_SUCCESS && g->selected == GEOM_DEMO_NORMALS) {
        static const sulfur_graphics_color axis_colors[3] = {
            {1.f, .36f, .42f, 1.f}, {.32f, .88f, .54f, 1.f}, {.41f, .68f, 1.f, 1.f},
        };
        static const char *const axes[3] = {"X", "Y", "Z"};
        for (size_t i = 0U; i < 3U && status == SULFUR_STATUS_SUCCESS; ++i) {
            const float ax = w - 134.f + (float)i * 40.f;
            status = sulfur_graphics_fill_rounded_rect(target, ax, 12.f, 12.f, 12.f, 3.f,
                axis_colors[i]);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_draw_text(target, axes[i], ax + 16.f, 23.f,
                    12.5f, 20.f, title_ink);
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && g->slider_a_label[0] != '\0') {
        status = sulfur_graphics_draw_text(target, g->slider_a_label, 330.f, 99.f,
            11.5f, 144.f, accent_ink);
    }
    if (status == SULFUR_STATUS_SUCCESS && g->slider_b_label[0] != '\0') {
        status = sulfur_graphics_draw_text(target, g->slider_b_label, 484.f, 99.f,
            11.5f, 144.f, accent_ink);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_render(g->ui, target, (float)g->display_scale);
    }
    return status;
}

sulfur_status geom_gallery_init(geom_gallery *gallery, const geom_cli_options *options, FILE *err)
{
    *gallery = (geom_gallery){
        .headless = options->headless,
        .redraw = true,
        .width = (float)GEOM_DEFAULT_WIDTH,
        .height = (float)GEOM_DEFAULT_HEIGHT,
        .display_scale = 1.f,
    };
    geom_area_init_defaults(&gallery->area);
    geom_shadows_init_defaults(&gallery->shadows);

    if (options->panorama_path != NULL) {
        geom_resolve_external_path(options->panorama_path, gallery->panorama_resolved,
            sizeof(gallery->panorama_resolved));
        gallery->has_panorama = true;
    }

    sulfur_status status = sulfur_event_context_create(NULL, &gallery->events);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_loop_create(gallery->events, NULL, &gallery->loop);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_input_context_create(&gallery->input);
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        if (options->headless) {
            gallery->window_id = 1U;
            status = sulfur_input_attach_event_loop(gallery->input, gallery->loop);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_context_create(&gallery->graphics);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_offscreen_target_create(gallery->graphics,
                    GEOM_DEFAULT_WIDTH, GEOM_DEFAULT_HEIGHT, &gallery->offscreen);
            }
        } else {
            sulfur_window_configuration win_cfg;
            sulfur_window_configuration_default(&win_cfg);
            win_cfg.title = "Sulfur Geometry and Materials";
            win_cfg.width = GEOM_DEFAULT_WIDTH;
            win_cfg.height = GEOM_DEFAULT_HEIGHT;
            win_cfg.min_width = GEOM_MIN_WIDTH;
            win_cfg.min_height = GEOM_MIN_HEIGHT;
            status = sulfur_window_context_create(&gallery->windows);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_window_attach_event_loop(gallery->windows, gallery->loop);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_window_attach_input(gallery->windows, gallery->input);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_window_create(gallery->windows, &win_cfg, &gallery->window);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_window_context_get_graphics(gallery->windows, &gallery->graphics);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_window_get_default_pane(gallery->window, &gallery->pane);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                sulfur_window_information info;
                status = sulfur_window_get_information(gallery->window, &info);
                if (status == SULFUR_STATUS_SUCCESS) {
                    gallery->window_id = info.id;
                    gallery->width = (float)info.logical_width;
                    gallery->height = (float)info.logical_height;
                    gallery->display_scale = info.display_scale > 0.0 ?
                        (float)info.display_scale : 1.f;
                }
            }
        }
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_ui_configuration ui_cfg = {
            .events = gallery->events,
            .input = gallery->input,
            .loop = gallery->loop,
            .graphics = gallery->graphics,
            .context_id = 1U,
            .window_id = gallery->window_id,
            .width = (double)gallery->width,
            .height = (double)gallery->height,
        };
        status = sulfur_ui_context_create(&ui_cfg, &gallery->ui);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_set_theme(gallery->ui, SULFUR_UI_THEME_DARK);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_create(gallery->ui, &gallery->prev_button);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = gallery_arrow_button(gallery->prev_button, true, &gallery->arrows[0]);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_accessibility(
            sulfur_ui_button_control(gallery->prev_button), "Previous demonstration", NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_create(gallery->ui, &gallery->next_button);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = gallery_arrow_button(gallery->next_button, false, &gallery->arrows[1]);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_accessibility(
            sulfur_ui_button_control(gallery->next_button), "Next demonstration", NULL);
    }
    for (size_t c = 0U; c < GEOM_CATEGORY_COUNT && status == SULFUR_STATUS_SUCCESS; ++c) {
        status = sulfur_ui_button_create(gallery->ui, &gallery->category_buttons[c]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_button_set_toggle(gallery->category_buttons[c], true);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_button_set_text(gallery->category_buttons[c], category_labels[c]);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_control_set_accessibility(
                sulfur_ui_button_control(gallery->category_buttons[c]), category_labels[c], NULL);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_create(gallery->ui, &gallery->reset_button);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_set_text(gallery->reset_button, "Reset");
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_create(gallery->ui, &gallery->option_a_button);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_create(gallery->ui, &gallery->option_b_button);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_create(gallery->ui, &gallery->slider_a);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_create(gallery->ui, &gallery->slider_b);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_create(gallery->ui, &gallery->check_a);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_create(gallery->ui, &gallery->check_b);
    }

    sulfur_event_subscription sub = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(gallery->events, &sulfur_ui_event_type, 0,
            on_ui_activated, gallery, &sub);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(gallery->events, &sulfur_ui_checkbox_event_type, 0,
            on_checkbox_changed, gallery, &sub);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(gallery->events, &sulfur_ui_slider_event_type, 0,
            on_slider_changed, gallery, &sub);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(gallery->events, &sulfur_input_event_type, 0,
            on_key_input, gallery, &sub);
    }
    if (status == SULFUR_STATUS_SUCCESS && !options->headless) {
        status = sulfur_event_on(gallery->events, &sulfur_window_event_type, 0,
            on_window_changed, gallery, &sub);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = layout_ui_controls(gallery, (double)gallery->width, (double)gallery->height);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = geom_gallery_select(gallery, options->initial_demo);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        if (err != NULL) {
            fprintf(err, "Geometry gallery initialization failed: %s\n",
                sulfur_status_string(status));
        }
        (void)geom_gallery_destroy(gallery);
    }
    return status;
}

sulfur_status geom_gallery_render_frame(geom_gallery *g)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    sulfur_graphics_shadow_view env_shadow = {0};
    sulfur_graphics_texture *env_atlas_tex = NULL;
    sulfur_graphics_light shadow_lights[4] = {0};
    sulfur_graphics_shadow_view shadow_views[11] = {0};
    size_t shadow_view_count = 0U;
    sulfur_mat4f shadow_view_mat = sulfur_mat4f_identity();
    sulfur_mat4f shadow_proj_mat = sulfur_mat4f_identity();

    if (g->selected == GEOM_DEMO_NORMALS && g->headless) {
        status = geom_normals_prepare_offscreen(&g->normals, g->time);
    } else if (g->selected == GEOM_DEMO_MATERIALS_PBR) {
        status = geom_materials_prepare_hdr(g->graphics, &g->shared, &g->materials,
            g->yaw, g->pitch, g->time, g->headless);
    } else if (g->selected == GEOM_DEMO_LIGHTING_ENVIRONMENT) {
        status = geom_env_prepare_shadows(&g->shared, &g->env, &env_shadow, &env_atlas_tex);
    } else if (g->selected == GEOM_DEMO_LIGHTING_SCENE && g->scene_lighting.dirty) {
        status = geom_scene_lighting_apply(&g->scene_lighting);
    } else if (g->selected == GEOM_DEMO_SHADOWS) {
        status = geom_shadows_render_atlas(g->graphics, &g->shared, &g->shadows,
            g->width, g->height, g->time, shadow_lights, shadow_views,
            &shadow_view_count, &shadow_view_mat, &shadow_proj_mat);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    sulfur_graphics_target *target = g->offscreen;
    if (g->headless) {
        status = sulfur_graphics_begin(target, GEOM_DEFAULT_WIDTH, GEOM_DEFAULT_HEIGHT, 1U);
    } else {
        status = sulfur_window_frame_begin(g->window, &target);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        status = sulfur_pane_frame_begin(g->pane, &target);
        if (status != SULFUR_STATUS_SUCCESS) {
            (void)sulfur_window_frame_end(g->window);
            return status;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    status = sulfur_graphics_clear(target, bg_color);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, 0.f, g->width, 0.f, g->height);
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        switch (g->selected) {
        case GEOM_DEMO_PRIMITIVES:
            status = geom_primitives_draw(target, &g->shared, &g->primitives,
                g->width, g->height, g->yaw, g->pitch, g->time);
            break;
        case GEOM_DEMO_MESH_CONSTRUCTION:
            status = geom_construction_draw(target, &g->construction,
                g->width, g->height, g->yaw, g->time);
            break;
        case GEOM_DEMO_NORMALS:
            if (g->headless) {
                status = geom_normals_draw_headless(target, &g->shared, &g->normals,
                    g->width, g->height, g->time);
            }
            break;
        case GEOM_DEMO_MATERIALS_TRADITIONAL:
        case GEOM_DEMO_MATERIALS_PBR:
            status = geom_materials_draw(target, &g->shared, &g->materials,
                g->width, g->height, g->yaw, g->pitch, g->time);
            break;
        case GEOM_DEMO_LIGHTING_AREA:
            status = geom_area_draw(target, &g->shared, &g->area, g->width, g->height,
                g->materials.roughness_bias, g->materials.metallic_bias,
                g->materials.exposure, g->materials.tone_map, g->time);
            break;
        case GEOM_DEMO_LIGHTING_ENVIRONMENT:
            status = geom_env_draw(target, &g->shared, &g->env,
                &env_shadow, env_atlas_tex, g->width, g->height);
            break;
        case GEOM_DEMO_LIGHTING_SCENE:
            status = geom_scene_lighting_draw(target, &g->scene_lighting, g->width, g->height);
            break;
        case GEOM_DEMO_SHADOWS:
            status = geom_shadows_draw(target, &g->shared, &g->shadows, shadow_lights,
                shadow_views, shadow_view_count, shadow_view_mat, shadow_proj_mat,
                g->width, g->height, g->time);
            break;
        }
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_header_overlay(g, target);
    }

    if (g->headless) {
        const sulfur_status end = sulfur_graphics_end(target);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    } else {
        const sulfur_status pane_end = sulfur_pane_frame_end(g->pane);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = pane_end;
        }
        if (status == SULFUR_STATUS_SUCCESS && g->selected == GEOM_DEMO_NORMALS) {
            status = geom_normals_draw_panes(&g->normals, g->time);
        }
        const sulfur_status win_end = sulfur_window_frame_end(g->window);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = win_end;
        }
    }

    if (status == SULFUR_STATUS_SUCCESS && !g->paused) {
        g->time = fmodf(g->time + (g->headless ? .06f : .02f), 628.31853f);
    }
    return status;
}

sulfur_status geom_gallery_destroy(geom_gallery *gallery)
{
    if (gallery == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = release_exclusive_demos(gallery);
    const sulfur_status shared_end = geom_shared_destroy(&gallery->shared);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = shared_end;
    }

    sulfur_ui_context_destroy(gallery->ui);
    sulfur_visual_destroy(gallery->arrows[0]);
    sulfur_visual_destroy(gallery->arrows[1]);
    gallery->arrows[0] = gallery->arrows[1] = NULL;
    gallery->ui = NULL;

    if (gallery->offscreen != NULL) {
        sulfur_graphics_target_destroy(gallery->offscreen);
        gallery->offscreen = NULL;
    }
    if (gallery->window != NULL) {
        const sulfur_status win_end = sulfur_window_destroy_checked(gallery->window);
        gallery->window = NULL;
        gallery->pane = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = win_end;
        }
    }
    if (gallery->windows != NULL) {
        const sulfur_status ctx_end = sulfur_window_context_destroy_checked(gallery->windows);
        gallery->windows = NULL;
        gallery->graphics = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = ctx_end;
        }
    } else if (gallery->graphics != NULL) {
        const sulfur_status gfx_end = sulfur_graphics_context_destroy(gallery->graphics);
        gallery->graphics = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = gfx_end;
        }
    }

    sulfur_input_context_destroy(gallery->input);
    gallery->input = NULL;
    sulfur_event_loop_destroy(gallery->loop);
    gallery->loop = NULL;
    sulfur_event_context_destroy(gallery->events);
    gallery->events = NULL;
    return status;
}

static sulfur_status verify_headless_readback(sulfur_graphics_target *target)
{
    const size_t total = (size_t)GEOM_DEFAULT_WIDTH * (size_t)GEOM_DEFAULT_HEIGHT * 4U;
    uint8_t *pixels = malloc(total);
    if (pixels == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = sulfur_graphics_target_read_rgba8(target, pixels, total);
    if (status == SULFUR_STATUS_SUCCESS) {
        size_t non_bg = 0U;
        const size_t start = (size_t)GEOM_DEFAULT_WIDTH * ((size_t)GEOM_HEADER_HEIGHT + 4U) * 4U;
        const uint8_t *ref = pixels + ((size_t)GEOM_DEFAULT_WIDTH * ((size_t)GEOM_DEFAULT_HEIGHT - 2U)) * 4U;
        for (size_t i = start; i < total; i += 4U) {
            if (memcmp(pixels + i, ref, 3U) != 0) {
                ++non_bg;
            }
        }
        if (non_bg < 1000U) {
            status = SULFUR_STATUS_COMPUTE_FAILED;
        }
    }
    free(pixels);
    return status;
}

int geom_run(int argc, char **argv)
{
    geom_cli_options options;
    const int parse_rc = geom_parse_args(argc, argv, &options, stdout, stderr);
    if (parse_rc != 0) {
        return parse_rc;
    }
    if (options.help || options.list) {
        return 0;
    }

    geom_gallery gallery;
    sulfur_status status = geom_gallery_init(&gallery, &options, stderr);
    if (status != SULFUR_STATUS_SUCCESS) {
        return 1;
    }

    uint32_t frames = 0U;
    if (options.headless) {
        while (status == SULFUR_STATUS_SUCCESS && frames < options.max_frames) {
            if (frames != 0U && gallery.selected == GEOM_DEMO_LIGHTING_SCENE) {
                gallery.scene_lighting.light_selection =
                    (gallery.scene_lighting.light_selection + 1U) % 8U;
                gallery.scene_lighting.dirty = true;
            }
            if (frames != 0U && gallery.selected == GEOM_DEMO_LIGHTING_ENVIRONMENT &&
                !gallery.has_panorama) {
                gallery.env.env_index = (frames + 1U) % 4U;
            }
            status = geom_gallery_render_frame(&gallery);
            if (status == SULFUR_STATUS_SUCCESS) {
                ++frames;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = verify_headless_readback(gallery.offscreen);
        }
    } else {
        sulfur_window_information info = {0};
        status = sulfur_window_get_information(gallery.window, &info);
        while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(gallery.window)) {
            const sulfur_window_information prev = info;
            status = sulfur_window_get_information(gallery.window, &info);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
            if (info.logical_width != prev.logical_width ||
                info.logical_height != prev.logical_height ||
                info.display_scale != prev.display_scale) {
                gallery.width = (float)info.logical_width;
                gallery.height = (float)info.logical_height;
                gallery.display_scale = info.display_scale > 0.0 ?
                    (float)info.display_scale : 1.f;
                if (info.logical_width > 0U && info.logical_height > 0U) {
                    status = layout_ui_controls(&gallery, (double)info.logical_width,
                        (double)info.logical_height);
                    if (status == SULFUR_STATUS_SUCCESS && gallery.selected == GEOM_DEMO_NORMALS) {
                        status = geom_normals_resize(gallery.window,
                            info.logical_width, info.logical_height, &gallery.normals);
                    }
                }
                gallery.redraw = true;
            }
            const bool animated = !gallery.paused &&
                gallery.selected != GEOM_DEMO_LIGHTING_ENVIRONMENT &&
                gallery.selected != GEOM_DEMO_LIGHTING_SCENE;
            if (status == SULFUR_STATUS_SUCCESS && !info.minimized &&
                info.logical_width > 0U && info.logical_height > 0U &&
                (gallery.redraw || sulfur_ui_is_dirty(gallery.ui) ||
                    animated || options.max_frames != 0U)) {
                gallery.redraw = false;
                status = geom_gallery_render_frame(&gallery);
                if (status == SULFUR_STATUS_SUCCESS && options.max_frames != 0U &&
                    ++frames >= options.max_frames) {
                    break;
                }
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                if (options.max_frames != 0U && !info.minimized) {
                    status = sulfur_event_loop_poll(gallery.loop);
                } else if (animated || gallery.redraw) {
                    status = sulfur_event_loop_wait_timeout(gallery.loop, 16666667ULL);
                } else {
                    status = sulfur_event_loop_wait(gallery.loop);
                }
            }
            size_t pending = 0U;
            do {
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_event_loop_dispatch(gallery.loop, 0U, NULL);
                }
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = gallery.pending_status;
                }
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_event_pending(gallery.events, &pending, NULL);
                }
            } while (status == SULFUR_STATUS_SUCCESS && pending != 0U);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_ui_last_error(gallery.ui);
            }
        }
    }

    const geom_demo_id final_demo = gallery.selected;
    const sulfur_status cleanup = geom_gallery_destroy(&gallery);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = cleanup;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Geometry gallery failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    printf("Rendered %u %s frame%s %s\n", frames, manifest[final_demo].slug,
        frames == 1U ? "" : "s", options.headless ? "offscreen" : "in a native window");
    return 0;
}
