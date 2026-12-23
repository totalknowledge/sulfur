#define _POSIX_C_SOURCE 200809L
#include "examples/graphics/gallery_arrows.h"
#include "examples/graphics/showcase.h"
#include "tests/integration/visual_example.h"

#include <sulfur/input.h>
#include <sulfur/ui.h>

#include "input/input_codes.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

enum { WIDTH = 1120, HEIGHT = 760, TOOLBAR = 73 };

typedef struct showcase_entry {
    const char *name, *title, *description;
    const showcase_demo *demo;
    unsigned mode;
    bool animated;
} showcase_entry;

static const showcase_entry entries[] = {
    {"graphics_demo", "Graphics in one frame", "Mix spatial, planar, sprite, buffered, and offscreen drawing in one window.", &showcase_graphics_demo, 0, true},
    {"mixed_coordinates", "Mixed coordinates", "Place one shared definition in four coordinate systems and edit each placement independently.", &showcase_coordinates, 0, false},
    {"planetary_frames", "Planetary frames", "An N-body orbit, geodetic placement and rotating reference frames.", &showcase_coordinates, 1, true},
    {"custom_coordinates", "Custom coordinates", "Transform geometry through an application-defined nonlinear chart.", &showcase_coordinates, 2, false},
    {"procedural_forest", "Procedural forest", "Reuse a tree definition across the forest and vary its density and individual placements.", &showcase_occurrences, 0, false},
    {"shared_buildings", "Shared buildings", "Compare shared authored edits and occurrence overrides across repeated building components.", &showcase_occurrences, 1, false},
    {"shared_animation", "Shared animation", "Compare a shared morph pose with independently phased animation of the same mesh.", &showcase_occurrences, 2, true},
    {"dimensions", "Planar and spatial layers", "Compare five ways to layer 2D and depth-tested 3D in a pane.", &showcase_dimensions, 0, true},
    {"panes", "Pane stacking", "Moving, overlapping panes change order and visibility while clipping their contents.", &showcase_panes, 0, true},
    {"buffered_panes", "Buffered panes", "Reuse an independently buffered foreground as other layers animate behind it.", &showcase_buffered_panes, 0, true},
    {"hybrid", "Hybrid rendering", "Compare direct drawing and retained GPU pane images. Use --retention to change the policy.", &showcase_hybrid, 0, true},
    {"virtual_pane", "Virtual panes", "Render offscreen, composite into a second virtual pane, then reuse the GPU textures.", &showcase_virtual_pane, 0, true},
    {"text", "Text and fonts", "Glyph metrics, alignment, translucency and text transforms across overlapping panes.", &showcase_text, 0, true},
    {"sprite_geometry", "Sprite geometry", "Compare alpha-derived sprite meshes at three error tolerances.", &showcase_sprite_geometry, 0, false},
    {"textures", "Texture sampling", "Sample an atlas with nearest and linear filters, transparency and live updates.", &showcase_textures, 0, true},
    {"coordinates", "Pane coordinates", "The same geometry in four views with independent projections.", &showcase_pane_coordinates, 0, true},
    {"geometry", "Planar geometry", "Vertex colors, indexed shapes and translucent overlays.", &showcase_geometry, 0, false},
    {"spatial", "Spatial drawing", "Orbit a group of 3D objects in perspective and orthographic views.", &showcase_spatial, 0, true},
    {"polygons", "Polygon tessellation", "Concave contours, triangulated holes and generated texture coordinates.", &showcase_polygons, 0, false},
    {"balls", "Bouncing balls", "2D rigid bodies with restitution and compound walls in a native window.", &showcase_balls, 0, true},
    {"window", "Native window", "Inspect decorations and scaling. F toggles fullscreen, M maximizes and N minimizes.", &showcase_window, 0, false},
    {"vulkan_interop", "Native Vulkan interoperability", "Record a custom Vulkan pipeline against Sulfur-managed geometry.", &showcase_native, 0, true},
    {"physics_3d", "Rigid bodies in 3D", "Watch angular motion and contact resolution as crates land.", &showcase_spatial, 1, true},
    {"shader_resources", "Shader resources", "Generate geometry, instance transforms and texture pixels in place across frames.", &showcase_shader_resources, 0, true},
    {"particles", "Particles", "Compare moving dust emitters with camera-facing textures, sparks and lit mesh debris.", &showcase_particles, 0, true},
    {"post_processing", "Post-processing", "Toggle ambient occlusion, bloom, color adjustment and a grading LUT on a lit scene.", &showcase_post_processing, 0, true},
    {"charts", "Solar energy", "Explore a day of sample readings with line, bar, scatter and step charts.", &showcase_charts, 0, false},
};

enum { GRAPHICS_DEMO_COUNT = 7, DEMO_COUNT = sizeof(entries) / sizeof(*entries) };

typedef struct showcase {
    showcase_frame frame;
    sulfur_event_context *events;
    sulfur_event_loop *loop;
    sulfur_input_context *input;
    sulfur_window_context *windows;
    sulfur_graphics_target *offscreen, *presented_target;
    sulfur_pane *content;
    sulfur_ui_context *ui;
    sulfur_ui_button *buttons[2];
    sulfur_visual *arrows[2];
    void *demo_state;
    size_t current, selected;
    bool dirty;
} showcase;

static sulfur_window_rect place_pane(const showcase_frame *frame, sulfur_window_rect bounds,
    uint32_t width, uint32_t height)
{
    const float scale = fminf((float)frame->width / width, (float)frame->height / height);
    bounds.x = (int32_t)((frame->width - width * scale) * .5f + bounds.x * scale);
    bounds.y = (int32_t)(frame->top + (frame->height - height * scale) * .5f + bounds.y * scale);
    bounds.width = (uint32_t)fmaxf(1, bounds.width * scale);
    bounds.height = (uint32_t)fmaxf(1, bounds.height * scale);
    return bounds;
}

sulfur_status showcase_create_pane(const showcase_frame *frame, const sulfur_pane_configuration *config,
    uint32_t width, uint32_t height, sulfur_pane **pane)
{
    sulfur_pane_configuration placed = *config;
    placed.bounds = place_pane(frame, config->bounds, width, height);
    return sulfur_pane_create(frame->window, &placed, pane);
}

sulfur_status showcase_position_pane(const showcase_frame *frame, sulfur_pane *pane, sulfur_window_rect bounds,
    uint32_t width, uint32_t height)
{
    bounds = place_pane(frame, bounds, width, height);
    return sulfur_pane_set_bounds(pane, &bounds);
}

static void turn_page(showcase *app, bool previous)
{
    const size_t first = app->selected < GRAPHICS_DEMO_COUNT ? 0 : GRAPHICS_DEMO_COUNT;
    const size_t count = first == 0 ? GRAPHICS_DEMO_COUNT : DEMO_COUNT - first;
    const size_t step = previous ? count - 1 : 1;
    app->selected = first + (app->selected - first + step) % count;
    app->dirty = true;
}

static sulfur_event_flow activated(const void *payload, void *user)
{
    showcase *app = user;
    const sulfur_ui_event *event = payload;
    if (event->kind == SULFUR_UI_ACTIVATED) {
        for (unsigned i = 0; i < 2; ++i) {
            if (event->control_id == sulfur_ui_control_id(sulfur_ui_button_control(app->buttons[i]))) {
                turn_page(app, i == 0);
                return SULFUR_EVENT_STOP;
            }
        }
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow input_event(const void *payload, void *user)
{
    showcase *app = user;
    const sulfur_input_event *event = payload;
    if (event->window_id != app->frame.window_info.id) return SULFUR_EVENT_CONTINUE;
    if (event->kind == SULFUR_INPUT_KEY_PRESSED) {
        if (event->control_index == KEY_PAGEUP || event->control_index == KEY_PAGEDOWN) {
            turn_page(app, event->control_index == KEY_PAGEUP);
            return SULFUR_EVENT_STOP;
        }
        if (event->control_index == KEY_ESC) {
            (void)sulfur_window_request_close(app->frame.window);
            return SULFUR_EVENT_STOP;
        }
    }
    if (app->current == DEMO_COUNT) return SULFUR_EVENT_CONTINUE;
    const showcase_demo *demo = entries[app->current].demo;
    if (app->demo_state != NULL && demo->input != NULL) {
        app->dirty = true;
        return demo->input(payload, app->demo_state);
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status switch_demo(showcase *app)
{
    app->frame.loop = app->loop;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (app->presented_target != NULL) {
        status = sulfur_graphics_target_wait(app->presented_target);
        app->presented_target = NULL;
    }
    if (status == SULFUR_STATUS_SUCCESS && app->content != NULL)
        status = sulfur_pane_invalidate(app->content);
    if (status == SULFUR_STATUS_SUCCESS && app->demo_state != NULL) {
        status = entries[app->current].demo->close(app->demo_state);
        app->demo_state = NULL;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        app->current = app->selected;
        app->frame.number = 0;
        app->frame.elapsed = 0.;
        const showcase_entry *entry = &entries[app->current];
        if (entry->demo->open != NULL) {
            status = entry->demo->open(&app->frame, entry->mode, &app->demo_state);
        }
    }
    return status;
}

static sulfur_status render(showcase *app, bool *presented)
{
    showcase_frame *frame = &app->frame;
    const showcase_entry *entry = &entries[app->current];
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (app->presented_target != NULL) {
        status = sulfur_graphics_target_wait(app->presented_target);
        app->presented_target = NULL;
    }
    if (status == SULFUR_STATUS_SUCCESS && entry->demo->prepare != NULL)
        status = entry->demo->prepare(app->demo_state, frame);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (frame->window == NULL) {
        frame->target = app->offscreen;
        status = sulfur_graphics_begin(frame->target, frame->width, frame->height, 1);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        status = entry->demo->draw(app->demo_state, frame);
        const sulfur_status end = sulfur_graphics_end(frame->target);
        *presented = status == SULFUR_STATUS_SUCCESS && end == SULFUR_STATUS_SUCCESS;
        app->presented_target = frame->target;
        return status == SULFUR_STATUS_SUCCESS ? end : status;
    }

    sulfur_graphics_target *target = NULL;
    status = sulfur_window_frame_begin(frame->window, &target);
    if (status != SULFUR_STATUS_SUCCESS || target == NULL) return status;
    status = sulfur_graphics_clear(target, (sulfur_graphics_color){.036f, .049f, .075f, 1});
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_frame_begin(app->content, &frame->target);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = entry->demo->draw(app->demo_state, frame);
        const sulfur_status end = sulfur_pane_frame_end(app->content);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
        if (status == SULFUR_STATUS_SUCCESS && entry->animated)
            status = sulfur_pane_invalidate(app->content);
    }
    if (status == SULFUR_STATUS_SUCCESS && entry->demo->draw_panes != NULL)
        status = entry->demo->draw_panes(app->demo_state, frame);
    if (status == SULFUR_STATUS_SUCCESS) {
        char title[160];
        const size_t first = app->current < GRAPHICS_DEMO_COUNT ? 0 : GRAPHICS_DEMO_COUNT;
        const size_t count = first == 0 ? GRAPHICS_DEMO_COUNT : DEMO_COUNT - first;
        snprintf(title, sizeof(title), "%zu / %zu   %s", app->current - first + 1, count, entry->title);
        status = sulfur_graphics_draw_text(target, title, 114, 27, 19,
            (float)frame->width - 124, (sulfur_graphics_color){.91f, .94f, 1, 1});
    }
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_graphics_draw_text(target, entry->description, 114, 50, 13,
            (float)frame->width - 124, (sulfur_graphics_color){.65f, .74f, .86f, 1});
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_ui_render(app->ui, target, frame->window_info.display_scale);
    const sulfur_status end = sulfur_window_frame_present(frame->window, presented);
    app->presented_target = target;
    frame->target = NULL;
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

static sulfur_status verify_offscreen(const showcase *app)
{
    const size_t size = (size_t)app->frame.width * app->frame.height * 4;
    uint8_t *pixels = malloc(size);
    if (pixels == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_status status = sulfur_graphics_target_read_rgba8(app->offscreen, pixels, size);
    if (status == SULFUR_STATUS_SUCCESS) {
        size_t changed = 0;
        for (size_t i = size / 4; i < size * 3 / 4 && changed < 250; i += 4)
            changed += memcmp(pixels, pixels + i, 3) != 0;
        if (changed < 250) status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    free(pixels);
    return status;
}

static int select_demo(const char *name)
{
    uint32_t page;
    if (sulfur_example_parse_frames(name, &page) && page <= DEMO_COUNT) return (int)page - 1;
    for (size_t i = 0; i < DEMO_COUNT; ++i) {
        if (strcmp(entries[i].name, name) == 0) return (int)i;
    }
    return -1;
}

int main(int argc, char **argv)
{
    showcase app = {.dirty = true, .current = DEMO_COUNT,
        .frame = {.width = WIDTH, .height = HEIGHT, .top = TOOLBAR, .retention = .6f}};
    sulfur_window_configuration config;
    sulfur_window_configuration_default(&config);
    config.title = "Sulfur Graphics Showcase";
    config.width = WIDTH;
    config.height = HEIGHT;
    config.min_width = 580;
    config.min_height = 370;
    bool headless = false;
    bool decoration_selected = false, display_selected = false;
    uint32_t limit = 0;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--list") == 0 || strcmp(argv[i], "--help") == 0) {
            puts("showcase [--demo NAME|PAGE] [--frames N] [--headless] [--retention 0..1] [--decoration MODE] [--font FONT]");
            puts("\nGraphics pages");
            for (size_t page = 0; page < DEMO_COUNT; ++page) {
                if (page == GRAPHICS_DEMO_COUNT) puts("\nWindow demonstrations");
                printf("%2zu  %-20s %s\n", page + 1, entries[page].name, entries[page].title);
            }
            return 0;
        }
        if (strcmp(argv[i], "--headless") == 0 || strcmp(argv[i], "--window") == 0) {
            if (display_selected) return 2;
            display_selected = true;
            headless = strcmp(argv[i], "--headless") == 0;
        } else if (strcmp(argv[i], "--once") == 0) limit = 1;
        else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc &&
            sulfur_example_parse_frames(argv[i + 1], &limit)) ++i;
        else if (strcmp(argv[i], "--demo") == 0 && i + 1 < argc) {
            const int selection = select_demo(argv[++i]);
            if (selection < 0) return 2;
            app.selected = (size_t)selection;
        } else if (strcmp(argv[i], "--retention") == 0 && i + 1 < argc) {
            char *end;
            const char *argument = argv[++i];
            const float retention = strtof(argument, &end);
            if (end == argument || *end != '\0' || !isfinite(retention) || retention < 0 || retention > 1) return 2;
            app.frame.retention = retention;
        } else if (strcmp(argv[i], "--font") == 0 && i + 1 < argc) {
            app.frame.font_path = argv[++i];
        } else if (strcmp(argv[i], "--borderless") == 0 || strcmp(argv[i], "--native") == 0 ||
            strcmp(argv[i], "--sulfur") == 0 || strcmp(argv[i], "--decoration") == 0) {
            if (decoration_selected) return 2;
            decoration_selected = true;
            const char *mode = argv[i];
            if (strcmp(mode, "--decoration") == 0 && i + 1 < argc) mode = argv[++i];
            if (strcmp(mode, "auto") == 0) config.decoration_mode = SULFUR_WINDOW_DECORATION_AUTO;
            else if (strcmp(mode, "libdecor") == 0 || strcmp(mode, "--native") == 0)
                config.decoration_mode = SULFUR_WINDOW_DECORATION_LIBDECOR;
            else if (strcmp(mode, "sulfur") == 0 || strcmp(mode, "--sulfur") == 0)
                config.decoration_mode = SULFUR_WINDOW_DECORATION_SULFUR;
            else if (strcmp(mode, "none") == 0 || strcmp(mode, "--borderless") == 0)
                config.decoration_mode = SULFUR_WINDOW_DECORATION_NONE;
            else return 2;
        } else {
            fprintf(stderr, "Unknown option: %s (use --help)\n", argv[i]);
            return 2;
        }
    }

    app.frame.decoration = config.decoration_mode;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
#define STEP(operation) do { if (status == SULFUR_STATUS_SUCCESS) status = (operation); } while (false)
    if (headless) {
        if (limit == 0) limit = 1;
        STEP(sulfur_graphics_context_create(&app.frame.graphics));
        STEP(sulfur_graphics_offscreen_target_create(app.frame.graphics, WIDTH, HEIGHT, &app.offscreen));
    } else {
        STEP(sulfur_event_context_create(NULL, &app.events));
        STEP(sulfur_event_loop_create(app.events, NULL, &app.loop));
        STEP(sulfur_input_context_create(&app.input));
        STEP(sulfur_window_context_create(&app.windows));
        STEP(sulfur_window_attach_event_loop(app.windows, app.loop));
        STEP(sulfur_window_attach_input(app.windows, app.input));
        STEP(sulfur_window_create(app.windows, &config, &app.frame.window));
        STEP(sulfur_window_get_information(app.frame.window, &app.frame.window_info));
        STEP(sulfur_window_context_get_graphics(app.windows, &app.frame.graphics));
        const sulfur_pane_configuration pane = {.bounds = {0, TOOLBAR, WIDTH, HEIGHT - TOOLBAR}, .visible = true,
            .stacking_order = -1};
        STEP(sulfur_pane_create(app.frame.window, &pane, &app.content));
        STEP(sulfur_pane_set_retention_override(app.content, 0));
        const sulfur_ui_configuration ui = {.events = app.events, .loop = app.loop, .input = app.input,
            .graphics = app.frame.graphics, .context_id = 1, .window_id = app.frame.window_info.id,
            .width = WIDTH, .height = HEIGHT};
        STEP(sulfur_ui_context_create(&ui, &app.ui));
        STEP(sulfur_ui_set_theme(app.ui, SULFUR_UI_THEME_DARK));
        for (unsigned i = 0; i < 2; ++i) {
            STEP(sulfur_ui_button_create(app.ui, &app.buttons[i]));
            STEP(gallery_arrow_button(app.buttons[i], i == 0, &app.arrows[i]));
            STEP(sulfur_ui_button_set_bounds(app.buttons[i], (sulfur_ui_rect){12 + 45 * i, 18, 40, 38}));
            STEP(sulfur_ui_control_set_accessibility(sulfur_ui_button_control(app.buttons[i]),
                i == 0 ? "Previous demonstration" : "Next demonstration", NULL));
        }
        sulfur_event_subscription subscription;
        STEP(sulfur_event_on(app.events, &sulfur_ui_event_type, 0, activated, &app, &subscription));
        STEP(sulfur_event_on(app.events, &sulfur_input_event_type, 0, input_event, &app, &subscription));
    }
    STEP(sulfur_graphics_set_retention_preference(app.frame.graphics, app.frame.retention));
    uint32_t total = 0;
    double previous_scale = 0;
    while (status == SULFUR_STATUS_SUCCESS && (headless || !sulfur_window_should_close(app.frame.window)) &&
        (limit == 0 || total < limit)) {
        if (!headless) {
            const bool active = app.current == DEMO_COUNT || app.dirty || entries[app.current].animated ||
                limit != 0 || sulfur_ui_is_dirty(app.ui);
            STEP(active ? sulfur_event_loop_wait_timeout(app.loop, 16000000) : sulfur_event_loop_wait(app.loop));
            STEP(sulfur_event_loop_dispatch(app.loop, 0, NULL));
            STEP(sulfur_window_get_information(app.frame.window, &app.frame.window_info));
            if (status != SULFUR_STATUS_SUCCESS || sulfur_window_should_close(app.frame.window)) break;
            const sulfur_window_information *info = &app.frame.window_info;
            app.dirty |= info->display_scale != previous_scale;
            previous_scale = info->display_scale;
            if (info->minimized || info->logical_width == 0 || info->logical_height <= TOOLBAR) continue;
            if (app.frame.width != info->logical_width || app.frame.height != info->logical_height - TOOLBAR) {
                app.frame.width = info->logical_width;
                app.frame.height = info->logical_height - TOOLBAR;
                const sulfur_window_rect bounds = {0, TOOLBAR, app.frame.width, app.frame.height};
                STEP(sulfur_pane_set_bounds(app.content, &bounds));
                STEP(sulfur_ui_set_region(app.ui, info->id, 0, 0, info->logical_width, info->logical_height));
                app.dirty = true;
            }
        }
        if (app.current != app.selected) STEP(switch_demo(&app));
        if (!app.dirty && !headless && limit == 0 && !entries[app.current].animated &&
            !sulfur_ui_is_dirty(app.ui)) continue;
        bool presented = false;
        STEP(render(&app, &presented));
        if (status != SULFUR_STATUS_SUCCESS)
            fprintf(stderr, "Frame %u: %s\n", app.frame.number + 1, sulfur_status_string(status));
        app.dirty = !presented;
        if (presented) {
            ++app.frame.number;
            ++total;
            app.frame.elapsed += 1. / 60.;
        }
    }
    if (app.presented_target != NULL) {
        const sulfur_status waited = sulfur_graphics_target_wait(app.presented_target);
        if (status == SULFUR_STATUS_SUCCESS) status = waited;
    }
    if (status == SULFUR_STATUS_SUCCESS && headless) status = verify_offscreen(&app);
    sulfur_pane_destroy(app.content);
    if (app.demo_state != NULL) {
        const sulfur_status closed = entries[app.current].demo->close(app.demo_state);
        if (status == SULFUR_STATUS_SUCCESS) status = closed;
        if (closed != SULFUR_STATUS_SUCCESS) fprintf(stderr, "Demonstration cleanup: %s\n", sulfur_status_string(closed));
    }
    sulfur_ui_context_destroy(app.ui);
    for (unsigned i = 0; i < 2; ++i) sulfur_visual_destroy(app.arrows[i]);
    sulfur_graphics_target_destroy(app.offscreen);
    if (app.windows != NULL) sulfur_window_context_destroy(app.windows);
    else if (app.frame.graphics != NULL) {
        const sulfur_status closed = sulfur_graphics_context_destroy(app.frame.graphics);
        if (status == SULFUR_STATUS_SUCCESS) status = closed;
    }
    sulfur_input_context_destroy(app.input);
    sulfur_event_loop_destroy(app.loop);
    sulfur_event_context_destroy(app.events);
#undef STEP
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "%s: %s\n", entries[app.selected].title, sulfur_status_string(status));
        return 1;
    }
    printf("Rendered %u %s frames %s\n", total, entries[app.selected].name, headless ? "offscreen" : "in a native window");
    return 0;
}
