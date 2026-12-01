#define _POSIX_C_SOURCE 200809L
#include "tests/integration/visual_example.h"
#include "examples/graphics/x3d_remote.h"

#include <sulfur/format/x3d_static_scene.h>
#include <sulfur/format/svg.h>
#include <sulfur/graphics_scene.h>
#include <sulfur/ui.h>
#include <sulfur/window.h>

#include <math.h>
#include <linux/input-event-codes.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <pthread.h>
#include <stdio.h>

#define WEB3D_EXAMPLES "/x3d/content/examples/"
#define ARCHIVE "https://www.web3d.org" WEB3D_EXAMPLES "X3dForWebAuthors/"
#define ARCHIVE_LICENSE "https://www.web3d.org/x3d/content/examples/license.txt"
#define HEADER "Chapter01TechnicalOverview/"
#define PRIMITIVES "Chapter02GeometryPrimitives/"
#define GROUPING "Chapter03Grouping/"
#define MATERIALS "Chapter05AppearanceMaterialTextures/"
#define INDEXED "Chapter06GeometryPointsLinesPolygons/"
#define LIGHTING "Chapter11LightingEnvironmentalEffects/"
#define TRIANGLES "Chapter13GeometryTrianglesQuadrilaterals/"
#define ENTRY(title, chapter, file, category, milestone) {title, ARCHIVE chapter file ".x3d", category, \
    milestone, "Web3D · X3D for Web Authors", ARCHIVE_LICENSE}

static const struct gallery_entry {
    const char *title, *url, *category, *milestone, *source, *license;
} manifest[] = {
    ENTRY("Empty Scene", HEADER, "EmptyScene", "Document", "XML inspection"),
    ENTRY("Header, Profile, Component, Unit and Meta", HEADER, "HeaderProfileComponentUnitMetaExample", "Metadata", "XML inspection"),
    ENTRY("Box", PRIMITIVES, "BoxExample", "Geometry primitives", "Primitive rendering"),
    ENTRY("Sphere", PRIMITIVES, "SphereExample", "Geometry primitives", "Primitive rendering"),
    ENTRY("Cylinder", PRIMITIVES, "CylinderExample", "Geometry primitives", "Primitive rendering"),
    ENTRY("Cone", PRIMITIVES, "ConeExample", "Geometry primitives", "Primitive rendering"),
    ENTRY("Group", GROUPING, "GroupExample", "Grouping", "Grouping"),
    ENTRY("Transform", GROUPING, "TransformExample", "Grouping", "Grouping"),
    ENTRY("Order of Operations 1", GROUPING, "OrderOfOperations1", "Transformation order", "Grouping"),
    ENTRY("Order of Operations 2", GROUPING, "OrderOfOperations2", "Transformation order", "Grouping"),
    ENTRY("Transform Center Offset for Rotation", GROUPING, "TransformCenterOffsetForRotation", "Rotation center", "Grouping"),
    ENTRY("Indexed Face Set", INDEXED, "IndexedFaceSetExample", "Lines and polygons", "Explicit geometry"),
    ENTRY("Indexed Line Set", INDEXED, "IndexedLineSetExample", "Lines and polygons", "Explicit geometry"),
    ENTRY("Line Set", INDEXED, "LineSetExample", "Lines and polygons", "Explicit geometry"),
    ENTRY("Line Set Comparison", INDEXED, "LineSetComparison", "Lines and polygons", "Explicit geometry"),
    ENTRY("Point Set", INDEXED, "PointSetExample", "Lines and polygons", "Explicit geometry"),
    ENTRY("Color Per Vertex", INDEXED, "ColorPerVertexExamples", "Lines and polygons", "Explicit geometry"),
    ENTRY("Triangle Set", TRIANGLES, "TriangleSetExample", "Triangles and quadrilaterals", "Explicit geometry"),
    ENTRY("Indexed Triangle Set", TRIANGLES, "IndexedTriangleSetExample", "Triangles and quadrilaterals", "Explicit geometry"),
    ENTRY("Triangle Strip Set", TRIANGLES, "TriangleStripSetExample", "Triangles and quadrilaterals", "Explicit geometry"),
    ENTRY("Indexed Triangle Strip Set", TRIANGLES, "IndexedTriangleStripSetExample", "Triangles and quadrilaterals", "Explicit geometry"),
    ENTRY("Triangle Fan Set", TRIANGLES, "TriangleFanSetExample", "Triangles and quadrilaterals", "Explicit geometry"),
    ENTRY("Indexed Triangle Fan Set", TRIANGLES, "IndexedTriangleFanSetExample", "Triangles and quadrilaterals", "Explicit geometry"),
    ENTRY("Quad Set", TRIANGLES, "QuadSetExample", "Triangles and quadrilaterals", "Explicit geometry"),
    ENTRY("Indexed Quad Set", TRIANGLES, "IndexedQuadSetExample", "Triangles and quadrilaterals", "Explicit geometry"),
    ENTRY("Authored Normals", TRIANGLES, "NormalExample", "Triangles and quadrilaterals", "Explicit geometry"),
    ENTRY("Indexed Triangle Set Comparison", TRIANGLES, "SummaryIndexedTriangleSets", "Triangles and quadrilaterals", "Explicit geometry"),
    ENTRY("Diffuse Color", MATERIALS, "DiffuseColor", "Materials", "Material properties"),
    ENTRY("Emissive Color", MATERIALS, "EmissiveColor", "Materials", "Material properties"),
    ENTRY("Specular Color", MATERIALS, "SpecularColor", "Materials", "Material properties"),
    ENTRY("Transparency", MATERIALS, "Transparency", "Materials", "Material properties"),
    ENTRY("Two-Sided Material", MATERIALS, "TwoSidedMaterialExample", "Materials", "Material properties"),
    ENTRY("Image Textures on Primitives", MATERIALS, "GeometryPrimitiveNodesImageTexture", "Textures", "ImageTexture"),
    ENTRY("Grayscale Checkerboard", MATERIALS, "PixelTextureBW", "Textures", "PixelTexture"),
    ENTRY("Pixel Texture Components", MATERIALS, "PixelTextureComponentExamples", "Textures", "PixelTexture"),
    ENTRY("Pixel Textures on Primitives", MATERIALS, "PixelTextureExample", "Textures", "PixelTexture"),
    ENTRY("Textured Snowman", MATERIALS, "PixelTextureSnowman", "Textures", "PixelTexture"),
    ENTRY("Packed Pixel Values", MATERIALS, "Table5_18PixelTexture", "Textures", "PixelTexture"),
    ENTRY("Pixel Texture Scaling", MATERIALS, "PixelTextureTransformScale", "Textures", "TextureTransform"),
    ENTRY("Transformed Cone Textures", MATERIALS, "TextureTransformExample", "Textures", "TextureTransform"),
    ENTRY("Combined Texture Transform", MATERIALS, "TextureTransformFull", "Textures", "TextureTransform"),
    ENTRY("Texture Scaling and Centers", MATERIALS, "TextureTransformScale", "Textures", "TextureTransform"),
    ENTRY("Texture Translation", MATERIALS, "TextureTransformTranslation", "Textures", "TextureTransform"),
    ENTRY("Primitives and Text", PRIMITIVES, "GeometryPrimitiveNodes", "Text", "Text and FontStyle"),
    ENTRY("Primitives and Text on White", PRIMITIVES, "GeometryPrimitiveNodesWhiteBackground", "Text", "Text and FontStyle"),
    ENTRY("Have Fun with X3D", PRIMITIVES, "TextHaveFunWithX3D", "Text", "Text and FontStyle"),
    ENTRY("Text Length and Extent", PRIMITIVES, "TextLengthMaxExtent", "Text", "Text and FontStyle"),
    ENTRY("Text Special Characters", PRIMITIVES, "TextSpecialCharacters", "Text", "Text and FontStyle"),
    ENTRY("Directional Light", LIGHTING, "DirectionalLightExample", "Lighting", "Authored lights"),
    ENTRY("Point Light", LIGHTING, "PointLightExample", "Lighting", "Authored lights"),
    ENTRY("Point Light Color", LIGHTING, "PointLightColor", "Lighting", "Authored lights"),
    ENTRY("Spotlight Cone", LIGHTING, "SpotLightExample", "Lighting", "Authored lights"),
    ENTRY("Spotlight Color", LIGHTING, "SpotLightColor", "Lighting", "Authored lights"),
    ENTRY("Spotlight Visualization", LIGHTING, "SpotLightVisualization", "Lighting", "Authored lights"),
    {"Bounding Box Illustration", ARCHIVE GROUPING "BoundingBoxIllustration.x3d",
        "Inline", "External bounds", "Web3D · X3D for Web Authors", ARCHIVE_LICENSE},
    {"Coordinate Axes Inline", ARCHIVE GROUPING "CoordinateAxesInlineExample.x3d",
        "Inline", "Coordinate systems", "Web3D · X3D for Web Authors", ARCHIVE_LICENSE},
    {"Kelp Forest Inline", ARCHIVE GROUPING "InlineKelpForest.x3d",
        "Inline", "Nested external resources", "Web3D · X3D for Web Authors", ARCHIVE_LICENSE},
};

enum { SCENE_COUNT = sizeof(manifest) / sizeof(manifest[0]) };
enum { PREVIOUS, NEXT, REFRESH, BUTTON_COUNT };
enum { NAVIGATION, NAV_TITLE, INFORMATION, FEATURE, FILENAME, VIEWPOINT, VIEWPORT, FOOTER, LAYOUT_PANES };
enum { GALLERY_MARGIN = 24 };

struct gallery_load {
    pthread_t thread;
    atomic_bool cancelled, done;
    size_t selection;
    x3d_remote_scene remote;
    sulfur_status status;
};

typedef struct gallery {
    sulfur_window *window;
    sulfur_ui_context *ui;
    sulfur_ui_button *buttons[BUTTON_COUNT];
    sulfur_svg *arrows[2];
    struct gallery_load *load, *shown_load;
    sulfur_x3d_document *document;
    sulfur_x3d *model;
    sulfur_scene_instance *instance;
    sulfur_graphics_scene_renderer *renderer;
    sulfur_graphics_context *graphics;
    sulfur_pane *scene_pane, *layout[LAYOUT_PANES];
    sulfur_layout_rect bounds[LAYOUT_PANES];
    sulfur_graphics_font *font;
    sulfur_graphics_target *scene_target;
    sulfur_window_rect scene_bounds;
    uint32_t viewpoint;
    bool scene_dirty, inspect;
    size_t selected, shown, scroll, last_scroll;
    bool redraw, load_pending, error;
    uint64_t window_id;
    char status[384];
} gallery;

static void note(gallery *state, bool error, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(state->status, sizeof(state->status), format, args);
    va_end(args);
    state->error = error;
    state->redraw = true;
}

static sulfur_status release_scene(gallery *state)
{
    if (state->renderer != NULL) {
        if (state->scene_target != NULL) {
            const sulfur_status status = sulfur_graphics_target_wait(state->scene_target);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
        const sulfur_status status = sulfur_graphics_scene_renderer_destroy(state->renderer);
        if (status != SULFUR_STATUS_SUCCESS && status != SULFUR_STATUS_DEVICE_LOST) {
            return status;
        }
        state->renderer = NULL;
    }
    sulfur_scene_instance_destroy(state->instance);
    sulfur_x3d_destroy(state->model);
    state->instance = NULL;
    state->model = NULL;
    return SULFUR_STATUS_SUCCESS;
}

static bool show_document(gallery *state, sulfur_x3d_document *document, sulfur_x3d *model, const char *source)
{
    sulfur_scene_instance *instance = NULL;
    sulfur_graphics_scene_renderer *renderer = NULL;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    if (status == SULFUR_STATUS_SUCCESS && asset->mesh_count != 0) {
        status = sulfur_scene_instance_create(asset, &instance);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_x3d_select_viewpoint(model, instance, 0);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_scene_renderer_create(state->graphics, instance, &renderer);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_scene_renderer_prepare(renderer, SULFUR_DEFORMATION_AUTO);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = release_scene(state);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        if (renderer != NULL) {
            (void)sulfur_graphics_scene_renderer_destroy(renderer);
        }
        sulfur_scene_instance_destroy(instance);
        sulfur_x3d_destroy(model);
        sulfur_x3d_document_destroy(document);
        note(state, true, "Scene preparation failed · %s", sulfur_status_string(status));
        return false;
    }

    sulfur_x3d_document_destroy(state->document);
    state->document = document;
    state->model = model;
    state->instance = instance;
    state->renderer = renderer;
    state->viewpoint = sulfur_x3d_get_scene_info(model)->initial_viewpoint;
    state->scene_dirty = true;
    state->inspect = false;
    state->shown = state->selected;
    state->scroll = 0;
    state->last_scroll = 0;
    const sulfur_x3d_info *info = sulfur_x3d_get_info(document);
    const sulfur_x3d_scene_info *scene = sulfur_x3d_get_scene_info(model);
    const char *milestone = renderer == NULL ? "Parsed only" :
        scene->unsupported_count != 0 ? "Partially supported" : "Rendered";
    if (scene->unsupported_count != 0) {
        const sulfur_x3d_document_diagnostic *unsupported = scene->inline_failure_count != 0 ?
            &scene->first_inline_failure : &scene->first_unsupported;
        note(state, false, "%s · %zu unsupported · %s%s%s%s%s at %zu:%zu · %s", milestone, scene->unsupported_count,
            unsupported->source[0] == '\0' ? "" : (strrchr(unsupported->source, '/') != NULL ?
                strrchr(unsupported->source, '/') + 1 : unsupported->source),
            unsupported->source[0] == '\0' ? "" : " · ", unsupported->node, unsupported->field[0] == '\0' ? "" : ".", unsupported->field,
            unsupported->line, unsupported->column, unsupported->reason);
    } else if (scene->mapping_fallback_count != 0) {
        note(state, false, "%s · %zu mapping fallbacks · %s", milestone, scene->mapping_fallback_count,
            scene->first_mapping_fallback.reason);
    } else {
        note(state, false, "%s · %s", milestone, source);
    }
    printf("X3D %zu/%d %s: %s, version %s, %s, %u meshes, %u documents\n", state->shown + 1, SCENE_COUNT,
        manifest[state->shown].title, source, info->version, milestone, asset->mesh_count, scene->document_count);
    if (scene->inline_failure_count != 0) {
        const sulfur_x3d_document_diagnostic *failure = &scene->first_inline_failure;
        fprintf(stderr, "Inline %s:%zu:%zu: %s (%zu unresolved)\n",
            failure->source, failure->line, failure->column, failure->reason, scene->inline_failure_count);
    }
    fflush(stdout);
    return true;
}

static bool gallery_cancelled(void *user)
{
    const struct gallery_load *job = user;
    return atomic_load_explicit(&job->cancelled, memory_order_relaxed);
}

static void *load_scene_worker(void *user)
{
    struct gallery_load *job = user;
    job->status = x3d_remote_open(&job->remote, manifest[job->selection].url);
    atomic_store_explicit(&job->done, true, memory_order_release);
    return NULL;
}

static void start_scene_load(gallery *state)
{
    state->load_pending = false;
    struct gallery_load *job = calloc(1, sizeof(*job));
    if (job == NULL) {
        note(state, true, "Could not allocate scene load");
        return;
    }
    job->selection = state->selected;
    x3d_remote_http_config(&job->remote.http);
    job->remote.cancelled = gallery_cancelled;
    job->remote.cancel_user = job;
    atomic_init(&job->done, false);
    atomic_init(&job->cancelled, false);
    if (pthread_create(&job->thread, NULL, load_scene_worker, job) != 0) {
        free(job);
        note(state, true, "Could not start scene load");
        return;
    }
    state->load = job;
}

static void select_scene(gallery *state, size_t selection)
{
    state->selected = selection;
    note(state, false, "Loading X3D and external resources…");
    if (state->load != NULL) {
        atomic_store_explicit(&state->load->cancelled, true, memory_order_relaxed);
        state->load_pending = true;
    } else {
        start_scene_load(state);
    }
}

static void poll_scene_load(gallery *state)
{
    struct gallery_load *job = state->load;
    if (job == NULL || !atomic_load_explicit(&job->done, memory_order_acquire)) return;
    pthread_join(job->thread, NULL);
    state->load = NULL;
    if (!atomic_load_explicit(&job->cancelled, memory_order_relaxed)) {
        if (job->status == SULFUR_STATUS_SUCCESS) {
            const bool shown = show_document(state, job->remote.document, job->remote.model, "remote XML");
            job->remote.document = NULL;
            job->remote.model = NULL;
            if (shown) {
                free(state->shown_load);
                state->shown_load = job;
                job = NULL;
            }
        } else {
            const sulfur_x3d_document_diagnostic *failure = &job->remote.diagnostic;
            const char *reason = failure->reason[0] == '\0' ? sulfur_status_string(job->status) : failure->reason;
            if (failure->line != 0) {
                note(state, true, "%s at %zu:%zu %s%s%s · %s", job->remote.label, failure->line, failure->column,
                    failure->node, failure->field[0] == '\0' ? "" : ".", failure->field, reason);
            } else {
                note(state, true, "%s · %s", job->remote.label, reason);
            }
        }
    }
    if (job != NULL) {
        x3d_remote_close(&job->remote);
        free(job);
    }
    if (state->load_pending) start_scene_load(state);
}

static sulfur_event_flow activated(const void *payload, void *user)
{
    const sulfur_ui_event *event = payload;
    gallery *state = user;
    if (event->kind == SULFUR_UI_ACTIVATED) {
        for (size_t i = 0; i < BUTTON_COUNT; ++i) {
            if (event->control_id != sulfur_ui_control_id(sulfur_ui_button_control(state->buttons[i]))) {
                continue;
            }
            size_t next = state->selected;
            if (i == PREVIOUS) {
                next = (next + SCENE_COUNT - 1) % SCENE_COUNT;
            }
            if (i == NEXT) {
                next = (next + 1) % SCENE_COUNT;
            }
            select_scene(state, next);
            break;
        }
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow window_changed(const void *payload, void *user)
{
    const sulfur_window_event *event = payload;
    gallery *state = user;
    if (event->window == state->window) {
        state->redraw = true;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow input_event(const void *payload, void *user)
{
    const sulfur_input_event *event = payload;
    gallery *state = user;
    if (event->window_id != state->window_id) {
        return SULFUR_EVENT_CONTINUE;
    }
    if ((event->kind == SULFUR_INPUT_KEY_PRESSED || event->kind == SULFUR_INPUT_KEY_REPEATED) &&
        event->control_index == KEY_F11) {
        if (event->kind == SULFUR_INPUT_KEY_PRESSED) {
            sulfur_window_info effective, requested;
            sulfur_status status = sulfur_window_get_info(state->window, &effective);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_window_get_requested_info(state->window, &requested);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                const bool pending = requested.fullscreen != effective.fullscreen;
                status = sulfur_window_set_fullscreen(state->window,
                    !(pending ? requested.fullscreen : effective.fullscreen));
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                note(state, true, "Fullscreen change failed · %s", sulfur_status_string(status));
            }
        }
        return SULFUR_EVENT_STOP;
    }
    if (event->kind == SULFUR_INPUT_KEY_PRESSED && state->renderer != NULL) {
        if (event->control_index == KEY_I) {
            state->inspect = !state->inspect;
            state->redraw = true;
        } else if (event->control_index == KEY_V) {
            const sulfur_x3d_scene_info *scene = sulfur_x3d_get_scene_info(state->model);
            const uint32_t next = (state->viewpoint + 1) % scene->viewpoint_count;
            sulfur_status status = sulfur_x3d_select_viewpoint(state->model, state->instance, next);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_scene_renderer_prepare(state->renderer, SULFUR_DEFORMATION_AUTO);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                state->viewpoint = next;
                state->scene_dirty = true;
                state->redraw = true;
            } else {
                if (sulfur_x3d_select_viewpoint(state->model, state->instance, state->viewpoint) == SULFUR_STATUS_SUCCESS) {
                    (void)sulfur_graphics_scene_renderer_prepare(state->renderer, SULFUR_DEFORMATION_AUTO);
                }
                note(state, true, "Viewpoint change failed · %s", sulfur_status_string(status));
            }
        }
    }
    if (event->kind == SULFUR_INPUT_SCROLLED && event->control_index == 0 && event->value != 0) {
        if (event->value > 0) {
            state->scroll = state->scroll < 3 ? 0 : state->scroll - 3;
        } else {
            state->scroll = state->last_scroll - state->scroll < 3 ? state->last_scroll : state->scroll + 3;
        }
        state->redraw = true;
    }
    return SULFUR_EVENT_CONTINUE;
}

static const sulfur_graphics_color
    background = {.047f, .067f, .098f, 1},
    panel = {.074f, .106f, .15f, 1},
    divider = {.15f, .22f, .30f, 1},
    bright = {.93f, .96f, 1, 1},
    muted = {.65f, .74f, .84f, 1},
    accent = {.41f, .82f, .80f, 1},
    warning = {1, .73f, .48f, 1};

typedef struct inspector {
    sulfur_graphics_target *target;
    sulfur_status status;
    float x, baseline, width;
    size_t row, offset, capacity;
} inspector;

static void label(inspector *view, sulfur_graphics_color color, float x, float y, float size, float max,
    const char *format, ...)
{
    if (view->status != SULFUR_STATUS_SUCCESS || max <= 0) {
        return;
    }
    char buffer[512];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    for (size_t i = 0; buffer[i] != '\0'; ++i) {
        if ((unsigned char)buffer[i] < 32) {
            buffer[i] = ' ';
        }
    }
    view->status = sulfur_graphics_draw_text(view->target, buffer, x, y, size, max, color);
}

static void row(inspector *view, sulfur_graphics_color color, unsigned indent, const char *format, ...)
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
    const float x = indent > 12 ? 144.0f : 12.0f * indent;
    label(view, color, view->x + x, view->baseline + 21 * (float)(index - view->offset),
        15, view->width - x, "%s", buffer);
}

static void details(gallery *state, inspector *tree, inspector *fields, const sulfur_x3d_info *info)
{
    if (info->node_count == 0) {
        row(tree, muted, 0, "Scene has no nodes");
    }
    for (uint32_t i = 0; i < info->node_count; ++i) {
        const sulfur_x3d_node *node = sulfur_x3d_get_node(state->document, i);
        const char *container = node->container_field;
        const char *suffix = !node->recognized ? "   [unsupported]" : "";
        const sulfur_graphics_color color = node->recognized ? bright : warning;
        if (node->use != NULL) {
            const sulfur_x3d_node *target = sulfur_x3d_get_node(state->document, node->use_target);
            row(tree, color, node->depth, "%s USE %s -> #%u%s", node->type, node->use, target->id, suffix);
        } else if (node->def != NULL) {
            row(tree, color, node->depth, "#%u %s DEF %s%s", i, node->type, node->def, suffix);
        } else {
            row(tree, color, node->depth, "%s%s%s%s", node->type,
                container != NULL ? " · " : "", container != NULL ? container : "", suffix);
        }
    }
    for (size_t i = 0; i < info->metadata_count; ++i) {
        const sulfur_x3d_metadata *entry = sulfur_x3d_get_metadata(state->document, i);
        if (entry->kind == SULFUR_X3D_META) {
            row(fields, muted, 0, "%s = %.180s", entry->name, entry->content);
        } else if (entry->kind == SULFUR_X3D_COMPONENT) {
            row(fields, accent, 0, "Component %s · level %d", entry->name, entry->level);
        } else {
            row(fields, accent, 0, "Unit %s · %s x %.10g", entry->category, entry->name, entry->conversion_factor);
        }
    }
    for (uint32_t i = 0; i < info->node_count; ++i) {
        const sulfur_x3d_node *node = sulfur_x3d_get_node(state->document, i);
        for (size_t j = 0; j < node->field_count; ++j) {
            const sulfur_x3d_field *field = sulfur_x3d_get_field(state->document, node->first_field + j);
            if (strcmp(field->name, "DEF") == 0 || strcmp(field->name, "USE") == 0) {
                continue;
            }
            row(fields, field->type == SULFUR_X3D_RAW ? warning : muted, 0, "%s.%s = %.180s%s",
                node->type, field->name, field->raw, field->type == SULFUR_X3D_RAW ? "   [raw]" : "");
        }
    }
    if (fields->row == 0) {
        row(fields, muted, 0, "No authored fields or resource URLs");
    }
}

static void layout_label(inspector *view, const gallery *state, sulfur_layout_rect bounds,
    sulfur_graphics_color color, float size, sulfur_graphics_text_alignment alignment, const char *format, ...)
{
    if (view->status != SULFUR_STATUS_SUCCESS || bounds.width < 1) {
        return;
    }
    char buffer[512];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    for (size_t i = 0; buffer[i] != '\0'; ++i) {
        if ((unsigned char)buffer[i] < 32) {
            buffer[i] = ' ';
        }
    }
    const float baseline = sulfur_graphics_text_baseline(state->graphics, (float)bounds.y, (float)bounds.height, size);
    view->status = sulfur_graphics_draw_font_text(view->target, state->font, buffer, (float)bounds.x, baseline,
        size, (float)bounds.width, alignment, color);
}

static sulfur_status draw(gallery *state, sulfur_graphics_target *target, const sulfur_window_info *info)
{
    const float width = (float)info->logical_width, height = (float)info->logical_height;
    const sulfur_layout_rect viewport = state->bounds[VIEWPORT];
    const sulfur_layout_rect footer = state->bounds[FOOTER];
    const float left = (float)viewport.x, available = (float)viewport.width;
    const float right = left + available, middle = left + available * .46f;
    const float panel_top = (float)viewport.y, panel_bottom = panel_top + (float)viewport.height;
    const float footer_top = (float)footer.y;
    const float footer_width = (float)footer.width;
    inspector view = {.target = target, .status = sulfur_graphics_clear(target, background)};
    if (view.status == SULFUR_STATUS_SUCCESS) {
        view.status = sulfur_graphics_set_orthographic(target, 0, width, 0, height);
    }
    const bool inspecting = state->renderer == NULL || state->inspect;
    if (inspecting && view.status == SULFUR_STATUS_SUCCESS) {
        view.status = sulfur_graphics_fill_rect(target, left, panel_top, available, panel_bottom - panel_top, panel);
    }
    if (inspecting && view.status == SULFUR_STATUS_SUCCESS) {
        view.status = sulfur_graphics_fill_rect(target, middle, panel_top + 10, 1, panel_bottom - panel_top - 20, divider);
    }
    const struct gallery_entry *entry = &manifest[state->document != NULL ? state->shown : state->selected];
    layout_label(&view, state, state->bounds[NAV_TITLE], bright, 18, SULFUR_GRAPHICS_TEXT_LEFT, "%zu / %d   %s",
        state->selected + 1, SCENE_COUNT, manifest[state->selected].title);
    layout_label(&view, state, state->bounds[FEATURE], accent, 15, SULFUR_GRAPHICS_TEXT_LEFT, "%s%s",
        entry->category, state->renderer != NULL ? " · I Inspect" : "");
    const char *filename = strrchr(entry->url, '/');
    layout_label(&view, state, state->bounds[FILENAME], muted, 15, SULFUR_GRAPHICS_TEXT_CENTER, "%s%s",
        state->document != NULL && state->shown != state->selected ? "Previous · " : "",
        filename != NULL ? filename + 1 : entry->url);
    const sulfur_x3d_info *document = sulfur_x3d_get_info(state->document);
    if (state->renderer != NULL) {
        const sulfur_x3d_scene_info *scene = sulfur_x3d_get_scene_info(state->model);
        const sulfur_scene_asset *asset = sulfur_x3d_get_scene(state->model);
        uint32_t occurrence;
        if (view.status == SULFUR_STATUS_SUCCESS) {
            view.status = sulfur_x3d_get_viewpoint(state->model, state->viewpoint, &occurrence);
        }
        if (view.status == SULFUR_STATUS_SUCCESS) {
            const sulfur_scene_camera *camera = &asset->cameras[asset->nodes[occurrence].camera];
            layout_label(&view, state, state->bounds[VIEWPOINT], bright, 15, SULFUR_GRAPHICS_TEXT_RIGHT, "%sView %u/%u · %s",
                scene->viewpoint_count > 1 ? "V · " : "", state->viewpoint + 1, scene->viewpoint_count, camera->name);
        }
        if (!inspecting) {
            label(&view, muted, left, footer_top + 45, 13, footer_width,
                "%s · X3D %s %s · %u meshes · %u occurrences · %zu unsupported", entry->source,
                document->version, document->profile, asset->mesh_count, asset->node_count, scene->unsupported_count);
        }
    } else if (document != NULL) {
        layout_label(&view, state, state->bounds[VIEWPOINT], muted, 15, SULFUR_GRAPHICS_TEXT_RIGHT, "X3D %s · %s · %u nodes",
            document->version, document->profile, document->node_count);
    }
    if (inspecting && document != NULL) {
        label(&view, accent, left + 14, panel_top + 29, 16, middle - left - 22, "Scene hierarchy");
        label(&view, accent, middle + 14, panel_top + 29, 16, right - middle - 24,
            "Fields, metadata and resource URLs");
        const size_t rows = (size_t)((panel_bottom - panel_top - 62) / 21);
        inspector tree = {.target = target, .status = view.status, .x = left + 14, .baseline = panel_top + 54,
            .width = middle - left - 24, .offset = state->scroll, .capacity = rows};
        inspector fields = tree;
        fields.x = middle + 14;
        fields.width = right - middle - 24;
        details(state, &tree, &fields, document);
        if (view.status == SULFUR_STATUS_SUCCESS) {
            view.status = tree.status != SULFUR_STATUS_SUCCESS ? tree.status : fields.status;
        }
        const size_t longest = tree.row > fields.row ? tree.row : fields.row;
        state->last_scroll = longest > rows ? longest - rows : 0;
        if (state->scroll > state->last_scroll) {
            state->scroll = state->last_scroll;
            state->redraw = true;
        }
        label(&view, muted, left, footer_top + 45, 13, footer_width,
            "%s · %s · %u unsupported nodes, %zu raw fields%s", entry->source, entry->category,
            document->unsupported_nodes, document->unsupported_fields, state->last_scroll == 0 ? "" : " · Scroll for more");
    } else if (state->document == NULL) {
        label(&view, muted, left + 14, panel_top + 31, 16, available - 28, "Waiting for a parsed document");
    }
    float hint_width = 0;
    if (view.status == SULFUR_STATUS_SUCCESS) {
        view.status = sulfur_graphics_text_measure(state->graphics, "F11 Fullscreen", 13, &hint_width);
    }
    const float hint_space = footer_width > hint_width * 2 ? hint_width + 16 : 0;
    label(&view, state->error ? warning : accent, left, footer_top + 19, 15, footer_width - hint_space, "%s", state->status);
    if (hint_space > 0) {
        label(&view, muted, left + footer_width - hint_width, footer_top + 19, 13, hint_width + 1, "F11 Fullscreen");
    }
    if (view.status == SULFUR_STATUS_SUCCESS) {
        view.status = sulfur_ui_render(state->ui, target, info->display_scale);
    }
    return view.status;
}

static sulfur_status gallery_layout(gallery *state, sulfur_pane *root)
{
    const sulfur_layout_size fill = {SULFUR_LAYOUT_SIZE_FILL, 1};
    const sulfur_pane_layout root_layout = {.mode = SULFUR_PANE_LAYOUT_COLUMN,
        .horizontal = SULFUR_LAYOUT_STRETCH_X, .gap = 6, .padding = {GALLERY_MARGIN, 12, GALLERY_MARGIN, 12}};
    const sulfur_pane_layout row = {.mode = SULFUR_PANE_LAYOUT_ROW, .vertical = SULFUR_LAYOUT_MIDDLE, .gap = 12};
    const sulfur_pane_layout leaf = {0};
    const struct {
        const sulfur_pane_layout *layout;
        sulfur_layout_item item;
        uint32_t parent;
        size_t position;
    } panes[LAYOUT_PANES] = {
        [NAVIGATION] = {&row, {.height = {SULFUR_LAYOUT_SIZE_FIXED, 42}}, LAYOUT_PANES, 0},
        [NAV_TITLE] = {&leaf, {.width = fill, .height = fill}, NAVIGATION, 0},
        [INFORMATION] = {&row, {.height = {SULFUR_LAYOUT_SIZE_FIXED, 25}}, LAYOUT_PANES, 1},
        [FEATURE] = {&leaf, {.width = fill, .height = fill}, INFORMATION, 0},
        [FILENAME] = {&leaf, {.width = fill, .height = fill}, INFORMATION, 1},
        [VIEWPOINT] = {&leaf, {.width = fill, .height = fill}, INFORMATION, 2},
        [VIEWPORT] = {&leaf, {.height = fill, .reserve_hidden = true}, LAYOUT_PANES, 2},
        [FOOTER] = {&leaf, {.height = {SULFUR_LAYOUT_SIZE_FIXED, 50}}, LAYOUT_PANES, 3},
    };
    sulfur_status status = sulfur_pane_set_layout(root, &root_layout);
    for (uint32_t i = 0; i < LAYOUT_PANES && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_pane *parent = panes[i].parent == LAYOUT_PANES ? root : state->layout[panes[i].parent];
        const sulfur_pane_config config = {.visible = true, .buffered = i == VIEWPORT, .stacking_order = 1};
        status = sulfur_pane_create(state->window, &config, &state->layout[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_set_layout(state->layout[i], panes[i].layout);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_insert_pane(parent, state->layout[i], panes[i].position, &panes[i].item);
        }
    }
    for (size_t i = 0; i < BUTTON_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_layout_item item = {.width = {SULFUR_LAYOUT_SIZE_FIXED, i == REFRESH ? 98 : 42},
            .height = {SULFUR_LAYOUT_SIZE_FIXED, 42}};
        status = sulfur_pane_insert_control(state->layout[NAVIGATION], sulfur_ui_button_control(state->buttons[i]),
            i == REFRESH ? 3 : i, &item);
    }
    state->scene_pane = state->layout[VIEWPORT];
    return status;
}

static sulfur_status controls(gallery *state, const sulfur_window_info *info)
{
    sulfur_status status = sulfur_ui_set_region(state->ui, info->id, 0, 0, info->logical_width, info->logical_height);
    for (size_t i = 0; i < LAYOUT_PANES && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_pane_get_layout_bounds(state->layout[i], &state->bounds[i], NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_layout_rect viewport = state->bounds[VIEWPORT];
        const double x = round(viewport.x), y = round(viewport.y);
        state->scene_bounds = (sulfur_window_rect){(int32_t)x, (int32_t)y,
            (uint32_t)(round(viewport.x + viewport.width) - x),
            (uint32_t)(round(viewport.y + viewport.height) - y)};
        state->scene_dirty = true;
    }
    return status;
}

static sulfur_status render_scene(gallery *state)
{
    if (!state->scene_dirty) {
        const sulfur_status reuse = sulfur_pane_frame_reuse(state->scene_pane);
        if (reuse != SULFUR_STATUS_RESOURCE_BUSY) {
            return reuse;
        }
    }

    uint32_t occurrence;
    sulfur_graphics_scene_draw draw = {.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(state->instance);
    for (uint32_t i = 0; i < asset->light_count; ++i) {
        const sulfur_scene_light *light = &asset->lights[i];
        if (light->enabled && light->shadow.requested && light->shadow.intensity > 0.f &&
            (!light->range_limited || light->range > 0.f)) {
            draw.shadow_atlas_size = 2048;
            break;
        }
    }
    sulfur_status status = sulfur_x3d_get_viewpoint(state->model, state->viewpoint, &occurrence);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_scene_camera_prepare(state->instance, occurrence,
            (float)state->scene_bounds.width / (float)state->scene_bounds.height, &draw.camera);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_begin(state->scene_pane, &state->scene_target);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_vec3f rgb = sulfur_x3d_get_scene_info(state->model)->background;
    status = sulfur_graphics_clear(state->scene_target, (sulfur_graphics_color){rgb.x, rgb.y, rgb.z, 1});
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_scene_renderer_draw(state->renderer, state->scene_target, &draw);
    }
    const sulfur_status end = sulfur_pane_frame_end(state->scene_pane);
    if (status == SULFUR_STATUS_SUCCESS && end == SULFUR_STATUS_SUCCESS) {
        state->scene_dirty = false;
    }
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

static sulfur_status frame(gallery *state, sulfur_pane *pane, const sulfur_window_info *info)
{
    sulfur_graphics_target *target;
    sulfur_status status = sulfur_window_frame_begin(state->window, &target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_pane_frame_begin(pane, &target);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw(state, target, info);
        const sulfur_status end = sulfur_pane_frame_end(pane);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    const bool show_scene = state->renderer != NULL && !state->inspect;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_visible(state->scene_pane, show_scene);
    }
    if (status == SULFUR_STATUS_SUCCESS && show_scene) {
        status = render_scene(state);
    }
    const sulfur_status end = sulfur_window_frame_end(state->window);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

int main(int argc, char **argv)
{
    gallery state = {.redraw = true};
    uint32_t limit = 0;
    uint32_t scene = 1;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--window") == 0) {
            continue;
        } else if (strcmp(argv[i], "--once") == 0) {
            limit = 1;
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc &&
            sulfur_example_parse_frames(argv[i + 1], &limit)) {
            ++i;
        } else if (strcmp(argv[i], "--scene") == 0 && i + 1 < argc &&
            sulfur_example_parse_frames(argv[i + 1], &scene) && scene <= SCENE_COUNT) {
            ++i;
        } else {
            fputs("Usage: x3d [--scene N] [--frames N]\n", stderr);
            return 1;
        }
    }
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_window_context *windows = NULL;
    sulfur_input_context *input = NULL;
    sulfur_pane *pane = NULL;
    sulfur_window_info info;
    sulfur_window_config window;
    sulfur_window_config_default(&window);
    window.title = "Sulfur X3D Gallery";
    window.width = 1024;
    window.height = 680;
    window.min_width = 650;
    window.min_height = 380;
    sulfur_status status = sulfur_event_context_create(NULL, &events);
#define STEP(expression) if (status == SULFUR_STATUS_SUCCESS) status = (expression)
    STEP(sulfur_event_loop_create(events, NULL, &loop));
    STEP(sulfur_window_context_create(&windows));
    STEP(sulfur_window_attach_event_loop(windows, loop));
    STEP(sulfur_input_context_create(&input));
    STEP(sulfur_window_attach_input(windows, input));
    STEP(sulfur_window_create(windows, &window, &state.window));
    STEP(sulfur_window_context_get_graphics(windows, &state.graphics));
    STEP(sulfur_window_get_default_pane(state.window, &pane));
    STEP(sulfur_graphics_get_default_font(state.graphics, &state.font));
    STEP(sulfur_window_get_info(state.window, &info));
    if (status == SULFUR_STATUS_SUCCESS) {
        state.window_id = info.id;
        const sulfur_ui_config ui = {.events = events, .loop = loop, .input = input, .graphics = state.graphics,
            .context_id = 1, .window_id = info.id, .width = info.logical_width, .height = info.logical_height};
        status = sulfur_ui_context_create(&ui, &state.ui);
    }
    STEP(sulfur_ui_set_theme(state.ui, SULFUR_UI_THEME_DARK));
    static const char *const arrow_svg[] = {
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24'>"
        "<path d='M19 12H5m6-6-6 6 6 6' fill='none' stroke='#eef3ff' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'/></svg>",
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24'>"
        "<path d='M5 12h14m-6-6 6 6-6 6' fill='none' stroke='#eef3ff' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'/></svg>",
    };
    static const char *const accessibility[] = {"Previous scene", "Next scene", "Refresh selected scene"};
    for (size_t i = 0; i < BUTTON_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_ui_button_create(state.ui, &state.buttons[i]);
        if (i == REFRESH) {
            STEP(sulfur_ui_button_set_text(state.buttons[i], "Refresh"));
        } else {
            STEP(sulfur_svg_load_string(arrow_svg[i], &state.arrows[i]));
            STEP(sulfur_ui_button_set_svg_icon(state.buttons[i], state.arrows[i], 22, 22));
            STEP(sulfur_ui_button_set_content_layout(state.buttons[i], SULFUR_UI_CONTENT_IMAGE_ONLY));
            STEP(sulfur_ui_button_set_alignment(state.buttons[i], SULFUR_UI_ALIGN_CENTER, SULFUR_UI_ALIGN_CENTER));
        }
        STEP(sulfur_ui_control_set_accessibility(sulfur_ui_button_control(state.buttons[i]), accessibility[i], NULL));
    }
    sulfur_event_subscription subscription;
    STEP(sulfur_event_on(events, &sulfur_ui_event_type, 0, activated, &state, &subscription));
    STEP(sulfur_event_on(events, &sulfur_window_event_type, 0, window_changed, &state, &subscription));
    STEP(sulfur_event_on(events, &sulfur_input_event_type, 0, input_event, &state, &subscription));
    STEP(gallery_layout(&state, pane));
    STEP(controls(&state, &info));
    if (status == SULFUR_STATUS_SUCCESS) {
        select_scene(&state, scene - 1U);
    }
    uint32_t frames = 0;
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(state.window)) {
        sulfur_window_info previous = info;
        status = sulfur_window_get_info(state.window, &info);
        if (status == SULFUR_STATUS_SUCCESS && (info.logical_width != previous.logical_width ||
            info.logical_height != previous.logical_height || info.display_scale != previous.display_scale)) {
            status = controls(&state, &info);
            state.redraw = true;
        }
        const bool finite_render = limit != 0 && state.load == NULL;
        if (status == SULFUR_STATUS_SUCCESS && !info.minimized &&
            (state.redraw || sulfur_ui_is_dirty(state.ui) || finite_render)) {
            state.redraw = false;
            status = frame(&state, pane, &info);
            if (status == SULFUR_STATUS_SUCCESS && finite_render && ++frames >= limit) {
                break;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = finite_render && !info.minimized ? sulfur_event_loop_poll(loop) :
                state.load != NULL || state.redraw ? sulfur_event_loop_wait_timeout(loop, 25000000) :
                sulfur_event_loop_wait(loop);
        }
        size_t pending = 0;
        do {
            STEP(sulfur_event_loop_dispatch(loop, 0, NULL));
            STEP(sulfur_event_pending(events, &pending, NULL));
        } while (status == SULFUR_STATUS_SUCCESS && pending != 0);
        STEP(sulfur_ui_last_error(state.ui));
        poll_scene_load(&state);
    }
#undef STEP
    if (state.load != NULL) {
        atomic_store_explicit(&state.load->cancelled, true, memory_order_relaxed);
        pthread_join(state.load->thread, NULL);
        x3d_remote_close(&state.load->remote);
        free(state.load);
    }
    const sulfur_status release = release_scene(&state);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = release;
    }
    sulfur_ui_context_destroy(state.ui);
    sulfur_svg_destroy(state.arrows[0]);
    sulfur_svg_destroy(state.arrows[1]);
    sulfur_window_destroy(state.window);
    sulfur_window_context_destroy(windows);
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    sulfur_x3d_document_destroy(state.document);
    free(state.shown_load);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "X3D gallery: %s\n", sulfur_status_string(status));
    }
    if (status == SULFUR_STATUS_SUCCESS && limit != 0 && state.error) {
        fprintf(stderr, "X3D gallery: %s\n", state.status);
        return 1;
    }
    return status == SULFUR_STATUS_SUCCESS ? 0 : 1;
}
