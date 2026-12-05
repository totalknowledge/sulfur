#define _POSIX_C_SOURCE 200809L

#include "examples/graphics/images.h"
#include "tests/integration/visual_example.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const images_demo_entry demo_manifest[IMAGES_DEMO_COUNT] = {
    {
        .kind = IMAGES_DEMO_PNG,
        .slug = "png",
        .title = "PNG Texture, Transparency & Sprites",
        .format = "PNG",
        .summary = "Color PNG, alpha checkerboard, sampling, rotation, 3D quad, and sprite silhouettes",
    },
    {
        .kind = IMAGES_DEMO_JPEG,
        .slug = "jpeg",
        .title = "JPEG Baseline, Progressive & Grayscale",
        .format = "JPEG",
        .summary = "Baseline, progressive, and grayscale JPEGs with sampling, tint, opacity, and 3D cubes",
    },
    {
        .kind = IMAGES_DEMO_SVG,
        .slug = "svg",
        .title = "SVG Vector Artwork, Scaling & Stylesheets",
        .format = "SVG",
        .summary = "Direct Vulkan SVG drawing, display-scale & multi-scale textures, CSS themes, and sprites",
    },
    {
        .kind = IMAGES_DEMO_WEBP,
        .slug = "webp",
        .title = "WebP Texture, Transparency & Sprites",
        .format = "WebP",
        .summary = "WebP alpha, sampling, and animated textures",
    },
};

static const sulfur_graphics_color bg_color = {.050f, .068f, .100f, 1.f};
static const sulfur_graphics_color header_color = {.082f, .114f, .164f, 1.f};
static const sulfur_graphics_color divider_color = {.16f, .23f, .32f, 1.f};
static const sulfur_graphics_color card_color = {.122f, .172f, .244f, 1.f};
static const sulfur_graphics_color title_color = {.93f, .96f, 1.f, 1.f};
static const sulfur_graphics_color subtitle_color = {.64f, .76f, .88f, 1.f};
static const sulfur_graphics_color accent_color = {.42f, .84f, .78f, 1.f};
static const sulfur_graphics_color caption_color = {.88f, .93f, .99f, 1.f};
static const sulfur_graphics_color white_color = {1.f, 1.f, 1.f, 1.f};

static bool equals_ignore_case(const char *a, const char *b)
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

static bool has_suffix_ignore_case(const char *path, const char *suffix)
{
    const size_t path_len = strlen(path);
    const size_t suffix_len = strlen(suffix);
    if (path_len < suffix_len) {
        return false;
    }
    return equals_ignore_case(path + path_len - suffix_len, suffix);
}

const images_demo_entry *images_manifest(size_t *count)
{
    if (count != NULL) {
        *count = IMAGES_DEMO_COUNT;
    }
    return demo_manifest;
}

bool images_find_demo(const char *name, images_demo_kind *out)
{
    if (name == NULL || out == NULL) {
        return false;
    }
    if (equals_ignore_case(name, "jpg")) {
        *out = IMAGES_DEMO_JPEG;
        return true;
    }
    for (size_t i = 0U; i < IMAGES_DEMO_COUNT; ++i) {
        if (equals_ignore_case(name, demo_manifest[i].slug)) {
            *out = demo_manifest[i].kind;
            return true;
        }
    }
    return false;
}

void images_print_usage(FILE *stream)
{
    fputs("Usage: images [FILE] [OPTIONS]\n"
          "\n"
          "Options:\n"
          "  --help         Show this help message and exit\n"
          "  --list         List available image demonstrations and exit\n"
          "  --demo NAME    Select initial demonstration (png, jpeg, svg, webp)\n"
          "  --frames N     Render N frames and exit\n"
          "  --headless     Render offscreen with Vulkan without opening a window\n"
          "  --edges        Show triangle wireframe overlay on sprite silhouettes\n",
          stream);
}

void images_print_list(FILE *stream)
{
    for (size_t i = 0U; i < IMAGES_DEMO_COUNT; ++i) {
        fprintf(stream, "%-6s [%-4s] %s - %s\n",
            demo_manifest[i].slug, demo_manifest[i].format,
            demo_manifest[i].title, demo_manifest[i].summary);
    }
}

int images_parse_args(int argc, char **argv, images_options *options, FILE *out, FILE *err)
{
    *options = (images_options){.initial_demo = IMAGES_DEMO_PNG};
    bool explicit_window = false;

    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            options->help = true;
            images_print_usage(out);
            return 0;
        }
        if (strcmp(arg, "--list") == 0) {
            options->list = true;
            images_print_list(out);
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
        if (strcmp(arg, "--edges") == 0) {
            options->edges = true;
            continue;
        }
        if (strcmp(arg, "--once") == 0) {
            options->max_frames = 1U;
            continue;
        }
        if (strcmp(arg, "--demo") == 0 || strncmp(arg, "--demo=", 7U) == 0) {
            const char *value = arg[6] == '=' ? arg + 7 : (i + 1 < argc ? argv[++i] : NULL);
            if (value == NULL || !images_find_demo(value, &options->initial_demo)) {
                fprintf(err, "Unknown demonstration: %s\n", value != NULL ? value : "(missing)");
                images_print_list(err);
                return 2;
            }
            options->demo_specified = true;
            continue;
        }
        if (strcmp(arg, "--frames") == 0 || strncmp(arg, "--frames=", 9U) == 0) {
            const char *value = arg[8] == '=' ? arg + 9 : (i + 1 < argc ? argv[++i] : NULL);
            if (value == NULL || !sulfur_example_parse_frames(value, &options->max_frames)) {
                fputs("Invalid frame count\n", err);
                return 2;
            }
            continue;
        }
        if (arg[0] != '-' && options->external_path == NULL) {
            options->external_path = arg;
            continue;
        }
        images_print_usage(err);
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

static bool try_candidate(const char *prefix, const char *middle, const char *relative,
    char *out, size_t capacity)
{
    if (prefix == NULL || prefix[0] == '\0') {
        return false;
    }
    const int n = middle != NULL ?
        snprintf(out, capacity, "%s/%s/%s", prefix, middle, relative) :
        snprintf(out, capacity, "%s/%s", prefix, relative);
    return n > 0 && (size_t)n < capacity && access(out, R_OK) == 0;
}

void images_resolve_bundled_asset(const char *relative, char *out, size_t capacity)
{
    if (access(relative, R_OK) == 0) {
        snprintf(out, capacity, "%s", relative);
        return;
    }
    const char *runfiles = getenv("RUNFILES_DIR");
    if (try_candidate(runfiles, "_main", relative, out, capacity) ||
        try_candidate(runfiles, NULL, relative, out, capacity)) {
        return;
    }
    const char *workspace = getenv("BUILD_WORKSPACE_DIRECTORY");
    if (try_candidate(workspace, NULL, relative, out, capacity)) {
        return;
    }
    char exe_path[3500];
    const ssize_t exe_len = readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1U);
    if (exe_len > 0) {
        exe_path[exe_len] = '\0';
        char exe_runfiles[3600];
        const int rn = snprintf(exe_runfiles, sizeof(exe_runfiles), "%s.runfiles", exe_path);
        if (rn > 0 && (size_t)rn < sizeof(exe_runfiles) &&
            try_candidate(exe_runfiles, "_main", relative, out, capacity)) {
            return;
        }
    }
    snprintf(out, capacity, "%s", relative);
}

void images_resolve_external_path(const char *input, char *out, size_t capacity)
{
    if (input[0] == '/') {
        snprintf(out, capacity, "%s", input);
        return;
    }
    const char *working_dir = getenv("BUILD_WORKING_DIRECTORY");
    if (working_dir != NULL && working_dir[0] != '\0') {
        const int n = snprintf(out, capacity, "%s/%s", working_dir, input);
        if (n > 0 && (size_t)n < capacity && access(out, R_OK) == 0) {
            return;
        }
        if (access(input, R_OK) == 0) {
            snprintf(out, capacity, "%s", input);
            return;
        }
        if (n > 0 && (size_t)n < capacity) {
            return;
        }
    }
    snprintf(out, capacity, "%s", input);
}

static void extract_basename(const char *path, char *out, size_t capacity)
{
    const char *slash = strrchr(path, '/');
    snprintf(out, capacity, "%s", slash != NULL ? slash + 1 : path);
}

static const char *infer_raster_format(const char *path)
{
    if (has_suffix_ignore_case(path, ".bmp")) {
        return "BMP";
    }
    if (has_suffix_ignore_case(path, ".ppm")) {
        return "PPM";
    }
    if (has_suffix_ignore_case(path, ".pgm")) {
        return "PGM";
    }
    return "Raster";
}

sulfur_status images_external_load(const char *path, images_external_asset *asset, FILE *err)
{
    *asset = (images_external_asset){0};
    images_resolve_external_path(path, asset->resolved_path, sizeof(asset->resolved_path));
    extract_basename(asset->resolved_path, asset->display_name, sizeof(asset->display_name));

    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (has_suffix_ignore_case(asset->resolved_path, ".svg")) {
        status = sulfur_svg_load_file(asset->resolved_path, &asset->svg);
        if (status == SULFUR_STATUS_SUCCESS) {
            snprintf(asset->format_name, sizeof(asset->format_name), "SVG");
            asset->preferred_demo = IMAGES_DEMO_SVG;
            asset->loaded = true;
            return SULFUR_STATUS_SUCCESS;
        }
    } else {
        status = sulfur_image_load_file(asset->resolved_path, NULL, &asset->image);
        if (status == SULFUR_STATUS_UNSUPPORTED || status == SULFUR_STATUS_INVALID_ARGUMENT) {
            if (sulfur_svg_load_file(asset->resolved_path, &asset->svg) == SULFUR_STATUS_SUCCESS) {
                snprintf(asset->format_name, sizeof(asset->format_name), "SVG");
                asset->preferred_demo = IMAGES_DEMO_SVG;
                asset->loaded = true;
                return SULFUR_STATUS_SUCCESS;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_image_info info;
            status = sulfur_image_get_info(asset->image, &info);
            if (status == SULFUR_STATUS_SUCCESS && info.pixel_format != SULFUR_IMAGE_RGBA8) {
                sulfur_image_destroy(asset->image);
                asset->image = NULL;
                status = SULFUR_STATUS_UNSUPPORTED;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_image_jpeg_info jpeg_info;
            sulfur_image_png_info png_info;
            if (sulfur_image_get_jpeg_info(asset->image, &jpeg_info) == SULFUR_STATUS_SUCCESS) {
                snprintf(asset->format_name, sizeof(asset->format_name), "JPEG");
                asset->preferred_demo = IMAGES_DEMO_JPEG;
            } else if (sulfur_image_get_png_info(asset->image, &png_info) == SULFUR_STATUS_SUCCESS) {
                snprintf(asset->format_name, sizeof(asset->format_name), "PNG");
                asset->preferred_demo = IMAGES_DEMO_PNG;
            } else if (has_suffix_ignore_case(asset->resolved_path, ".webp")) {
                snprintf(asset->format_name, sizeof(asset->format_name), "WebP");
                asset->preferred_demo = IMAGES_DEMO_WEBP;
            } else {
                snprintf(asset->format_name, sizeof(asset->format_name), "%s",
                    infer_raster_format(asset->resolved_path));
                asset->preferred_demo = IMAGES_DEMO_PNG;
            }
            asset->loaded = true;
            return SULFUR_STATUS_SUCCESS;
        }
    }

    if (err != NULL) {
        fprintf(err, "Could not load %s: %s\n", asset->resolved_path, sulfur_status_string(status));
    }
    images_external_destroy(asset);
    return status;
}

void images_external_destroy(images_external_asset *asset)
{
    if (asset == NULL) {
        return;
    }
    sulfur_image_destroy(asset->image);
    sulfur_svg_destroy(asset->svg);
    *asset = (images_external_asset){0};
}

sulfur_status images_create_unit_quad(sulfur_graphics_context *graphics,
    sulfur_graphics_geometry **quad)
{
    static const float positions[8] = {0.f, 0.f, 1.f, 0.f, 1.f, 1.f, 0.f, 1.f};
    static const uint32_t indices[6] = {0U, 1U, 2U, 0U, 2U, 3U};
    const sulfur_graphics_geometry_desc desc = {
        .positions = positions,
        .position_components = 2U,
        .vertex_count = 4U,
        .texcoords = positions,
        .indices = indices,
        .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    return sulfur_graphics_geometry_create(graphics, &desc, quad);
}

sulfur_status images_draw_card_frame(sulfur_graphics_target *target, float x, float y,
    float width, float height, const char *label)
{
    sulfur_status status = sulfur_graphics_fill_rounded_rect(target, x, y, width, height, 8.f,
        card_color);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, label, x + 11.f, y + 23.f, 15.f,
            width - 22.f, caption_color);
    }
    return status;
}

sulfur_status images_draw_checkerboard(sulfur_graphics_target *target, float x, float y,
    float width, float height, float tile)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t row = 0U; (float)row * tile < height && status == SULFUR_STATUS_SUCCESS; ++row) {
        for (uint32_t col = 0U; (float)col * tile < width && status == SULFUR_STATUS_SUCCESS; ++col) {
            const float shade = (row + col) % 2U == 0U ? .43f : .64f;
            status = sulfur_graphics_fill_rect(target,
                x + (float)col * tile, y + (float)row * tile, tile, tile,
                (sulfur_graphics_color){shade, shade, shade, 1.f});
        }
    }
    return status;
}

sulfur_status images_draw_planar_quad(sulfur_graphics_target *target, sulfur_graphics_geometry *quad,
    sulfur_graphics_texture *texture, float center_x, float center_y, float width, float height,
    float angle, const sulfur_graphics_image_region *region, sulfur_graphics_filter filter,
    sulfur_graphics_color tint)
{
    const sulfur_mat4f origin = sulfur_transform_translation_f32((sulfur_vec3f){-.5f, -.5f, 0.f});
    const sulfur_mat4f size = sulfur_transform_scale_f32((sulfur_vec3f){width, height, 1.f});
    const sulfur_mat4f center = sulfur_transform_translation_f32(
        (sulfur_vec3f){center_x, center_y, 0.f});
    const sulfur_mat4f rotation = sulfur_transform_rotate_z_f32(angle);
    sulfur_status status = sulfur_graphics_set_mapping(target, sulfur_transform_compose_f32(center,
        sulfur_transform_compose_f32(rotation, sulfur_transform_compose_f32(size, origin))));
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, quad, texture, region, filter, tint);
    }
    const sulfur_status reset = sulfur_graphics_set_mapping(target, sulfur_mat4f_identity());
    return status == SULFUR_STATUS_SUCCESS ? reset : status;
}

sulfur_status images_draw_sprite_slot(sulfur_graphics_target *target,
    sulfur_graphics_sprite_geometry *sprite, sulfur_graphics_texture *texture,
    uint32_t source_width, uint32_t source_height, float x, float y, float width, float height,
    sulfur_graphics_filter filter, bool draw_edges, const char *level_name)
{
    const float scale = fminf((width - 8.f) / (float)source_width,
        (height - 22.f) / (float)source_height);
    const float origin_x = x + .5f * (width - scale * (float)source_width);
    const float origin_y = y + .5f * (height - 22.f - scale * (float)source_height);
    const sulfur_mat4f placement = sulfur_transform_compose_f32(
        sulfur_transform_translation_f32((sulfur_vec3f){origin_x, origin_y, 0.f}),
        sulfur_transform_scale_uniform_f32(scale));

    sulfur_graphics_geometry *geometry = NULL;
    sulfur_graphics_sprite_mesh_view mesh = {0};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (sprite != NULL) {
        status = sulfur_graphics_sprite_geometry_get_geometry(sprite, &geometry);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_sprite_geometry_get_mesh(sprite, &mesh);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && geometry != NULL) {
        status = sulfur_graphics_set_mapping(target, placement);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw_textured(target, geometry, texture, NULL, filter,
                white_color);
        }
        const sulfur_status reset = sulfur_graphics_set_mapping(target, sulfur_mat4f_identity());
        if (status == SULFUR_STATUS_SUCCESS) {
            status = reset;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && draw_edges && mesh.index_count <= 3600U) {
        const sulfur_graphics_color wire = {.08f, .12f, .18f, .78f};
        for (uint32_t tri = 0U; tri < mesh.index_count && status == SULFUR_STATUS_SUCCESS; tri += 3U) {
            for (uint32_t e = 0U; e < 3U && status == SULFUR_STATUS_SUCCESS; ++e) {
                const float *a = mesh.positions + 2U * mesh.indices[tri + e];
                const float *b = mesh.positions + 2U * mesh.indices[tri + (e + 1U) % 3U];
                status = sulfur_graphics_stroke_line(target,
                    origin_x + scale * a[0], origin_y + scale * a[1],
                    origin_x + scale * b[0], origin_y + scale * b[1], .8f, wire);
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        char text[40];
        snprintf(text, sizeof(text), "%s · %u tris", level_name, mesh.index_count / 3U);
        status = sulfur_graphics_draw_text(target, text, x + 2.f, y + height - 3.f,
            11.f, width - 4.f, caption_color);
    }
    return status;
}

static sulfur_status release_active_demo(images_gallery *gallery)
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
    if (gallery->png.active) {
        const sulfur_status end = images_png_destroy(&gallery->png);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (gallery->jpeg.active) {
        const sulfur_status end = images_jpeg_destroy(&gallery->jpeg);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (gallery->svg.active) {
        const sulfur_status end = images_svg_destroy(&gallery->svg);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    return status;
}

static sulfur_status sync_control_states(images_gallery *gallery)
{
    if (gallery->ui == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = sulfur_ui_button_set_text(gallery->filter_button,
        gallery->view.filter == SULFUR_GRAPHICS_FILTER_NEAREST ?
        "Filter: Nearest" : "Filter: Linear");
    if (status == SULFUR_STATUS_SUCCESS) {
        const bool has_sprites = gallery->selected != IMAGES_DEMO_JPEG;
        status = sulfur_ui_control_set_enabled(
            sulfur_ui_checkbox_control(gallery->edges_checkbox), has_sprites);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_enabled(
            sulfur_ui_checkbox_control(gallery->theme_checkbox),
            gallery->selected == IMAGES_DEMO_SVG);
    }
    return status;
}

static sulfur_status append_pane(sulfur_pane *parent, sulfur_pane **pane,
    const sulfur_pane_layout *layout, sulfur_layout_item item)
{
    sulfur_status status = sulfur_pane_create_detached(pane);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_layout(*pane, layout);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_insert_pane(parent, *pane, sulfur_pane_child_count(parent), &item);
    }
    return status;
}

static sulfur_status create_layout(images_gallery *gallery)
{
    const sulfur_layout_size fill = {SULFUR_LAYOUT_SIZE_FILL, 1.0};
    const sulfur_layout_item stretch = {.width = fill, .height = fill};
    sulfur_status status = sulfur_pane_create_detached(&gallery->layout_root);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_layout(gallery->layout_root, &(sulfur_pane_layout){
            .mode = SULFUR_PANE_LAYOUT_COLUMN});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = append_pane(gallery->layout_root, &gallery->toolbar, &(sulfur_pane_layout){
            .mode = SULFUR_PANE_LAYOUT_ROW, .vertical = SULFUR_LAYOUT_MIDDLE,
            .gap = 6, .padding = {.left = 20, .right = 10, .top = 62, .bottom = 10}},
            (sulfur_layout_item){.width = fill, .height = {SULFUR_LAYOUT_SIZE_FIXED, IMAGES_HEADER_HEIGHT}});
    }
    const struct {
        sulfur_ui_control *control;
        double width, height, left_margin;
    } controls[] = {
        {sulfur_ui_button_control(gallery->prev_button), 44, 34, 0},
        {sulfur_ui_button_control(gallery->next_button), 44, 34, 0},
        {sulfur_ui_button_control(gallery->filter_button), 142, 34, 4},
        {sulfur_ui_slider_control(gallery->scale_slider), 0, 32, 0},
        {sulfur_ui_checkbox_control(gallery->edges_checkbox), 102, 34, 6},
        {sulfur_ui_checkbox_control(gallery->theme_checkbox), 128, 34, 2},
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_size_limits(sulfur_ui_slider_control(gallery->scale_slider),
            152, 0, 332, 0);
    }
    for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < sizeof(controls) / sizeof(controls[0]); ++i) {
        if (i == 3) {
            status = append_pane(gallery->toolbar, &gallery->scale_caption,
                &(sulfur_pane_layout){.margin.left = 4}, (sulfur_layout_item){
                    .width = {SULFUR_LAYOUT_SIZE_FIXED, 86}, .height = {SULFUR_LAYOUT_SIZE_FIXED, 34}});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_control_set_margin(controls[i].control,
                (sulfur_layout_insets){.left = controls[i].left_margin});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_insert_control(gallery->toolbar, controls[i].control,
                sulfur_pane_child_count(gallery->toolbar), &(sulfur_layout_item){
                    .width = controls[i].width > 0 ? (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, controls[i].width} : fill,
                    .height = {SULFUR_LAYOUT_SIZE_FIXED, controls[i].height}});
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = append_pane(gallery->layout_root, &gallery->comparison, &(sulfur_pane_layout){
            .mode = SULFUR_PANE_LAYOUT_COLUMN, .gap = 10,
            .padding = {.left = 20, .right = 20, .bottom = 16}}, stretch);
    }
    for (size_t row = 0; status == SULFUR_STATUS_SUCCESS && row < IMAGES_CARDS_PER_ROW; ++row) {
        status = append_pane(gallery->comparison, &gallery->rows[row], &(sulfur_pane_layout){
            .mode = SULFUR_PANE_LAYOUT_ROW}, stretch);
        for (size_t col = 0; status == SULFUR_STATUS_SUCCESS && col < IMAGES_CARDS_PER_ROW; ++col) {
            status = append_pane(gallery->rows[row], &gallery->cards[row * IMAGES_CARDS_PER_ROW + col],
                &(sulfur_pane_layout){0}, stretch);
        }
    }
    return status;
}

static sulfur_status resize_layout(images_gallery *gallery, double width, double height)
{
    sulfur_status status = sulfur_ui_set_region(gallery->ui, gallery->window_id, 0, 0, width, height);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_arrange(gallery->layout_root,
            (sulfur_layout_rect){.width = width, .height = height});
    }
    return status;
}

sulfur_status images_gallery_select(images_gallery *gallery, images_demo_kind next)
{
    if ((unsigned)next >= IMAGES_DEMO_COUNT) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const bool had_active = gallery->png.active || gallery->jpeg.active || gallery->svg.active;
    sulfur_status status = release_active_demo(gallery);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    gallery->selected = next;
    if (next == IMAGES_DEMO_PNG || next == IMAGES_DEMO_WEBP) {
        status = images_png_prepare(gallery->graphics, gallery->window,
            gallery->external.loaded ? &gallery->external : NULL, next, &gallery->png);
    } else if (next == IMAGES_DEMO_JPEG) {
        status = images_jpeg_prepare(gallery->graphics,
            gallery->external.loaded ? &gallery->external : NULL, &gallery->jpeg);
    } else {
        status = images_svg_prepare(gallery->graphics,
            gallery->external.loaded ? &gallery->external : NULL, &gallery->view, &gallery->svg);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sync_control_states(gallery);
    }
    for (size_t row = 0; status == SULFUR_STATUS_SUCCESS && row < IMAGES_CARDS_PER_ROW; ++row) {
        status = sulfur_pane_set_layout(gallery->rows[row], &(sulfur_pane_layout){
            .mode = SULFUR_PANE_LAYOUT_ROW, .gap = next == IMAGES_DEMO_JPEG ? 12 : 14});
    }
    if (status == SULFUR_STATUS_SUCCESS && had_active) {
        ++gallery->switch_count;
    }
    gallery->redraw = true;
    return status;
}

static sulfur_event_flow on_ui_activated(const void *payload, void *user)
{
    const sulfur_ui_event *event = payload;
    images_gallery *gallery = user;
    if (event->kind != SULFUR_UI_ACTIVATED || gallery->pending_status != SULFUR_STATUS_SUCCESS) {
        return SULFUR_EVENT_CONTINUE;
    }
    if (event->control_id == sulfur_ui_control_id(sulfur_ui_button_control(gallery->prev_button))) {
        const images_demo_kind prev = (images_demo_kind)(
            ((unsigned)gallery->selected + IMAGES_DEMO_COUNT - 1U) % IMAGES_DEMO_COUNT);
        gallery->pending_status = images_gallery_select(gallery, prev);
    } else if (event->control_id ==
        sulfur_ui_control_id(sulfur_ui_button_control(gallery->next_button))) {
        const images_demo_kind next = (images_demo_kind)(
            ((unsigned)gallery->selected + 1U) % IMAGES_DEMO_COUNT);
        gallery->pending_status = images_gallery_select(gallery, next);
    } else if (event->control_id ==
        sulfur_ui_control_id(sulfur_ui_button_control(gallery->filter_button))) {
        gallery->view.filter = gallery->view.filter == SULFUR_GRAPHICS_FILTER_LINEAR ?
            SULFUR_GRAPHICS_FILTER_NEAREST : SULFUR_GRAPHICS_FILTER_LINEAR;
        gallery->pending_status = sync_control_states(gallery);
        gallery->redraw = true;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow on_checkbox_changed(const void *payload, void *user)
{
    const sulfur_ui_checkbox_event *event = payload;
    images_gallery *gallery = user;
    if (event->control_id ==
        sulfur_ui_control_id(sulfur_ui_checkbox_control(gallery->edges_checkbox))) {
        gallery->view.edges = event->value == SULFUR_UI_CHECKBOX_CHECKED;
        gallery->redraw = true;
    } else if (event->control_id ==
        sulfur_ui_control_id(sulfur_ui_checkbox_control(gallery->theme_checkbox))) {
        gallery->view.svg_stylesheet = event->value == SULFUR_UI_CHECKBOX_CHECKED;
        gallery->redraw = true;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow on_slider_changed(const void *payload, void *user)
{
    const sulfur_ui_slider_event *event = payload;
    images_gallery *gallery = user;
    if (event->control_id ==
        sulfur_ui_control_id(sulfur_ui_slider_control(gallery->scale_slider))) {
        gallery->view.zoom_scale = (float)event->value;
        gallery->redraw = true;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow on_window_changed(const void *payload, void *user)
{
    const sulfur_window_event *event = payload;
    images_gallery *gallery = user;
    if (event->window == gallery->window) {
        gallery->redraw = true;
    }
    return SULFUR_EVENT_CONTINUE;
}

static const char *active_subtitle(const images_gallery *gallery)
{
    if (gallery->selected == IMAGES_DEMO_PNG || gallery->selected == IMAGES_DEMO_WEBP) {
        return gallery->png.subtitle;
    }
    if (gallery->selected == IMAGES_DEMO_JPEG) {
        return gallery->jpeg.subtitle;
    }
    return gallery->svg.subtitle;
}

static const char *active_format(const images_gallery *gallery)
{
    if ((gallery->selected == IMAGES_DEMO_PNG || gallery->selected == IMAGES_DEMO_WEBP) &&
        gallery->png.format_label[0] != '\0') {
        return gallery->png.format_label;
    }
    if (gallery->selected == IMAGES_DEMO_JPEG && gallery->jpeg.format_label[0] != '\0') {
        return gallery->jpeg.format_label;
    }
    return demo_manifest[gallery->selected].format;
}

static sulfur_status draw_gallery(images_gallery *gallery, sulfur_graphics_target *target)
{
    const float w = gallery->view.width;
    const float h = gallery->view.height;
    sulfur_layout_rect caption;
    sulfur_status status = sulfur_pane_get_layout_bounds(gallery->scale_caption, &caption, NULL);
    for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < IMAGES_CARD_COUNT; ++i) {
        status = sulfur_pane_get_layout_bounds(gallery->cards[i], &gallery->view.cards[i], NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target, bg_color);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, 0.f, w, 0.f, h);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rect(target, 0.f, 0.f, w, (float)IMAGES_HEADER_HEIGHT - 6.f,
            header_color);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rect(target, 0.f, (float)IMAGES_HEADER_HEIGHT - 6.f, w, 1.f,
            divider_color);
    }

    char heading[192];
    snprintf(heading, sizeof(heading), "%u / %u · %s [%s]",
        (unsigned)gallery->selected + 1U, (unsigned)IMAGES_DEMO_COUNT,
        demo_manifest[gallery->selected].title, active_format(gallery));
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, heading, 20.f, 30.f, 21.f, w - 40.f,
            title_color);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, active_subtitle(gallery), 20.f, 51.f, 14.f,
            w - 40.f, subtitle_color);
    }
    char scale_text[32];
    snprintf(scale_text, sizeof(scale_text), "Scale %.2fx", (double)gallery->view.zoom_scale);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, scale_text, (float)caption.x,
            (float)caption.y + 22.f, 14.f, (float)caption.width, accent_color);
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        if (gallery->selected == IMAGES_DEMO_PNG || gallery->selected == IMAGES_DEMO_WEBP) {
            status = images_png_draw(target, &gallery->png, &gallery->view);
        } else if (gallery->selected == IMAGES_DEMO_JPEG) {
            status = images_jpeg_draw(target, &gallery->jpeg, &gallery->view);
        } else {
            status = images_svg_draw(target, &gallery->svg, &gallery->view);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, 0.f, w, 0.f, h);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_render(gallery->ui, target, (double)gallery->view.display_scale);
    }
    return status;
}

sulfur_status images_gallery_init(images_gallery *gallery, const images_options *options, FILE *err)
{
    *gallery = (images_gallery){
        .headless = options->headless,
        .redraw = true,
        .view = {
            .width = (float)IMAGES_DEFAULT_WIDTH,
            .height = (float)IMAGES_DEFAULT_HEIGHT,
            .display_scale = 1.f,
            .zoom_scale = 1.f,
            .angle = .52f,
            .filter = SULFUR_GRAPHICS_FILTER_LINEAR,
            .edges = options->edges,
            .svg_stylesheet = true,
        },
    };

    sulfur_status status = SULFUR_STATUS_SUCCESS;
    images_demo_kind initial = options->initial_demo;
    if (options->external_path != NULL) {
        status = images_external_load(options->external_path, &gallery->external, err);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (!options->demo_specified) {
            initial = gallery->external.preferred_demo;
        }
    }

    status = sulfur_event_context_create(NULL, &gallery->events);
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
                    IMAGES_DEFAULT_WIDTH, IMAGES_DEFAULT_HEIGHT, &gallery->offscreen);
            }
        } else {
            sulfur_window_config window_cfg;
            sulfur_window_config_default(&window_cfg);
            window_cfg.title = "Sulfur Image Gallery";
            window_cfg.width = IMAGES_DEFAULT_WIDTH;
            window_cfg.height = IMAGES_DEFAULT_HEIGHT;
            window_cfg.min_width = IMAGES_MIN_WIDTH;
            window_cfg.min_height = IMAGES_MIN_HEIGHT;
            status = sulfur_window_context_create(&gallery->windows);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_window_attach_event_loop(gallery->windows, gallery->loop);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_window_attach_input(gallery->windows, gallery->input);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_window_create(gallery->windows, &window_cfg, &gallery->window);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_window_context_get_graphics(gallery->windows, &gallery->graphics);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_window_get_default_pane(gallery->window, &gallery->pane);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                sulfur_window_info info;
                status = sulfur_window_get_info(gallery->window, &info);
                if (status == SULFUR_STATUS_SUCCESS) {
                    gallery->window_id = info.id;
                    gallery->view.width = (float)info.logical_width;
                    gallery->view.height = (float)info.logical_height;
                    gallery->view.display_scale = info.display_scale > 0.0 ?
                        (float)info.display_scale : 1.f;
                }
            }
        }
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_ui_config ui_cfg = {
            .events = gallery->events,
            .input = gallery->input,
            .loop = gallery->loop,
            .graphics = gallery->graphics,
            .context_id = 1U,
            .window_id = gallery->window_id,
            .width = (double)gallery->view.width,
            .height = (double)gallery->view.height,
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
        status = sulfur_ui_button_set_text(gallery->prev_button, "<-");
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_accessibility(
            sulfur_ui_button_control(gallery->prev_button), "Previous demonstration", NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_create(gallery->ui, &gallery->next_button);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_set_text(gallery->next_button, "->");
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_accessibility(
            sulfur_ui_button_control(gallery->next_button), "Next demonstration", NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_create(gallery->ui, &gallery->filter_button);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_accessibility(
            sulfur_ui_button_control(gallery->filter_button), "Toggle sampling filter", NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_create(gallery->ui, &gallery->scale_slider);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_range(gallery->scale_slider, 0.25, 2.50);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_step(gallery->scale_slider, 0.05);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_wheel_increment(gallery->scale_slider, 0.10);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_value(gallery->scale_slider, 1.0, false);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_accessibility(
            sulfur_ui_slider_control(gallery->scale_slider), "Image scale", NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_create(gallery->ui, &gallery->edges_checkbox);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_text(gallery->edges_checkbox, "Edges");
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_value(gallery->edges_checkbox,
            options->edges ? SULFUR_UI_CHECKBOX_CHECKED : SULFUR_UI_CHECKBOX_UNCHECKED, false);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_accessibility(
            sulfur_ui_checkbox_control(gallery->edges_checkbox), "Show sprite triangle edges", NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_create(gallery->ui, &gallery->theme_checkbox);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_text(gallery->theme_checkbox, "CSS Theme");
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_value(gallery->theme_checkbox,
            SULFUR_UI_CHECKBOX_CHECKED, false);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_accessibility(
            sulfur_ui_checkbox_control(gallery->theme_checkbox), "Apply SVG CSS stylesheet", NULL);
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
    if (status == SULFUR_STATUS_SUCCESS && !options->headless) {
        status = sulfur_event_on(gallery->events, &sulfur_window_event_type, 0,
            on_window_changed, gallery, &sub);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = create_layout(gallery);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = resize_layout(gallery, (double)gallery->view.width,
            (double)gallery->view.height);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = images_gallery_select(gallery, initial);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        if (err != NULL && options->external_path == NULL) {
            fprintf(err, "Image gallery initialization failed: %s\n",
                sulfur_status_string(status));
        }
        (void)images_gallery_destroy(gallery);
    }
    return status;
}

sulfur_status images_gallery_render_frame(images_gallery *gallery)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (gallery->selected == IMAGES_DEMO_SVG) {
        status = images_svg_sync(gallery->graphics, gallery->pane, &gallery->svg, &gallery->view);
    } else if (gallery->selected == IMAGES_DEMO_WEBP && gallery->png.animation != NULL) {
        const uint64_t now = gallery->headless ?
            (gallery->png.animation_started ? gallery->png.last_tick_ns + 16666667U : 0U) :
            sulfur_event_loop_now_ns(gallery->loop);
        status = images_png_sync(&gallery->png, now);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    if (gallery->headless) {
        status = sulfur_graphics_begin(gallery->offscreen,
            IMAGES_DEFAULT_WIDTH, IMAGES_DEFAULT_HEIGHT, 1U);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        status = draw_gallery(gallery, gallery->offscreen);
        const sulfur_status end = sulfur_graphics_end(gallery->offscreen);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    } else {
        sulfur_graphics_target *target = NULL;
        status = sulfur_window_frame_begin(gallery->window, &target);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        status = sulfur_pane_frame_begin(gallery->pane, &target);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = draw_gallery(gallery, target);
            const sulfur_status pane_end = sulfur_pane_frame_end(gallery->pane);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = pane_end;
            }
        }
        const sulfur_status win_end = sulfur_window_frame_end(gallery->window);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = win_end;
        }
    }

    if (status == SULFUR_STATUS_SUCCESS && gallery->selected == IMAGES_DEMO_JPEG) {
        gallery->view.angle = fmodf(gallery->view.angle + .018f, 6.2831853f);
    }
    return status;
}

sulfur_status images_gallery_destroy(images_gallery *gallery)
{
    if (gallery == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = release_active_demo(gallery);
    sulfur_ui_context_destroy(gallery->ui);
    gallery->ui = NULL;
    for (size_t i = 0; i < IMAGES_CARD_COUNT; ++i) {
        sulfur_pane_destroy(gallery->cards[i]);
    }
    for (size_t row = 0; row < IMAGES_CARDS_PER_ROW; ++row) {
        sulfur_pane_destroy(gallery->rows[row]);
    }
    sulfur_pane_destroy(gallery->comparison);
    sulfur_pane_destroy(gallery->scale_caption);
    sulfur_pane_destroy(gallery->toolbar);
    sulfur_pane_destroy(gallery->layout_root);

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
    images_external_destroy(&gallery->external);
    return status;
}

static sulfur_status verify_headless_readback(sulfur_graphics_target *target)
{
    const size_t total = (size_t)IMAGES_DEFAULT_WIDTH * (size_t)IMAGES_DEFAULT_HEIGHT * 4U;
    uint8_t *pixels = malloc(total);
    if (pixels == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = sulfur_graphics_target_read_rgba8(target, pixels, total);
    if (status == SULFUR_STATUS_SUCCESS) {
        size_t non_bg = 0U;
        const size_t start = (size_t)IMAGES_DEFAULT_WIDTH * (size_t)IMAGES_HEADER_HEIGHT * 4U;
        const uint8_t *ref = pixels + ((size_t)IMAGES_DEFAULT_WIDTH * ((size_t)IMAGES_DEFAULT_HEIGHT - 2U)) * 4U;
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

int images_run(int argc, char **argv)
{
    images_options options;
    const int parse_rc = images_parse_args(argc, argv, &options, stdout, stderr);
    if (parse_rc != 0) {
        return parse_rc;
    }
    if (options.help || options.list) {
        return 0;
    }

    images_gallery gallery;
    sulfur_status status = images_gallery_init(&gallery, &options, stderr);
    if (status != SULFUR_STATUS_SUCCESS) {
        return 1;
    }

    uint32_t frames = 0U;
    if (options.headless) {
        while (status == SULFUR_STATUS_SUCCESS && frames < options.max_frames) {
            status = images_gallery_render_frame(&gallery);
            if (status == SULFUR_STATUS_SUCCESS) {
                ++frames;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = verify_headless_readback(gallery.offscreen);
        }
    } else {
        sulfur_window_info info = {0};
        status = sulfur_window_get_info(gallery.window, &info);
        while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(gallery.window)) {
            const sulfur_window_info previous = info;
            status = sulfur_window_get_info(gallery.window, &info);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
            if (info.logical_width != previous.logical_width ||
                info.logical_height != previous.logical_height ||
                info.display_scale != previous.display_scale) {
                gallery.view.width = (float)info.logical_width;
                gallery.view.height = (float)info.logical_height;
                gallery.view.display_scale = info.display_scale > 0.0 ?
                    (float)info.display_scale : 1.f;
                if (info.logical_width > 0U && info.logical_height > 0U) {
                    status = resize_layout(&gallery, (double)info.logical_width,
                        (double)info.logical_height);
                }
                gallery.redraw = true;
            }
            const bool animated = gallery.selected == IMAGES_DEMO_JPEG ||
                (gallery.png.animation != NULL && (gallery.png.playback.loop ||
                    gallery.png.playback.time < gallery.png.clip.end));
            if (status == SULFUR_STATUS_SUCCESS && !info.minimized &&
                info.logical_width > 0U && info.logical_height > 0U &&
                (gallery.redraw || sulfur_ui_is_dirty(gallery.ui) ||
                    animated || options.max_frames != 0U)) {
                gallery.redraw = false;
                status = images_gallery_render_frame(&gallery);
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

    const images_demo_kind final_demo = gallery.selected;
    const sulfur_status cleanup = images_gallery_destroy(&gallery);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = cleanup;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Image gallery failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    printf("Rendered %u %s frame%s %s\n", frames, demo_manifest[final_demo].format,
        frames == 1U ? "" : "s", options.headless ? "offscreen" : "on Wayland");
    return 0;
}
