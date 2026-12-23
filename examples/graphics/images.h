#ifndef SULFUR_EXAMPLES_GRAPHICS_IMAGES_H
#define SULFUR_EXAMPLES_GRAPHICS_IMAGES_H

#include <sulfur/animation.h>
#include <sulfur/event.h>
#include <sulfur/format/image.h>
#include <sulfur/format/svg.h>
#include <sulfur/graphics.h>
#include <sulfur/graphics_svg.h>
#include <sulfur/input.h>
#include <sulfur/ui.h>
#include <sulfur/window.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

enum {
    IMAGES_DEFAULT_WIDTH = 1120,
    IMAGES_DEFAULT_HEIGHT = 880,
    IMAGES_MIN_WIDTH = 780,
    IMAGES_MIN_HEIGHT = 600,
    IMAGES_HEADER_HEIGHT = 106,
    IMAGES_CARDS_PER_ROW = 3,
    IMAGES_CARD_COUNT = 9,
    IMAGES_PNG_SPRITES = 3,
    IMAGES_JPEG_SAMPLES = 3,
    IMAGES_SVG_SCALES = 3,
    IMAGES_SVG_SPRITES = 3,
    IMAGES_DEMO_COUNT = 4,
};

typedef enum images_demo_kind {
    IMAGES_DEMO_PNG = 0,
    IMAGES_DEMO_JPEG = 1,
    IMAGES_DEMO_SVG = 2,
    IMAGES_DEMO_WEBP = 3,
} images_demo_kind;

typedef struct images_demo_entry {
    images_demo_kind kind;
    const char *slug;
    const char *title;
    const char *format;
    const char *summary;
} images_demo_entry;

typedef struct images_options {
    const char *external_path;
    images_demo_kind initial_demo;
    bool demo_specified;
    bool headless;
    bool edges;
    bool help;
    bool list;
    uint32_t max_frames;
} images_options;

typedef struct images_external_asset {
    char resolved_path[4096];
    char display_name[128];
    char format_name[32];
    images_demo_kind preferred_demo;
    sulfur_visual *visual;
    const sulfur_image *image;
    const sulfur_svg *svg;
    bool loaded;
} images_external_asset;

typedef struct images_view_state {
    float width;
    float height;
    float display_scale;
    float zoom_scale;
    float angle;
    sulfur_layout_rect cards[IMAGES_CARD_COUNT];
    sulfur_graphics_filter filter;
    bool edges;
    bool svg_stylesheet;
} images_view_state;

typedef struct images_png_demo {
    sulfur_image_information image;
    sulfur_image_png_information png;
    sulfur_image *animation;
    sulfur_image_animation_information animation_info;
    sulfur_animation_clip clip;
    sulfur_animation_playback playback;
    uint64_t last_tick_ns;
    uint32_t frame_index;
    bool animation_started;
    bool has_png_info;
    char format_label[32];
    char subtitle[192];
    sulfur_graphics_texture *texture;
    sulfur_graphics_geometry *quad;
    sulfur_graphics_sprite_geometry *sprites[IMAGES_PNG_SPRITES];
    bool active;
} images_png_demo;

typedef struct images_jpeg_sample {
    sulfur_image_information info;
    sulfur_image_jpeg_information jpeg;
    bool has_jpeg_info;
    sulfur_graphics_texture *texture;
} images_jpeg_sample;

typedef struct images_jpeg_demo {
    images_jpeg_sample samples[IMAGES_JPEG_SAMPLES];
    size_t sample_count;
    bool bundled;
    char format_label[32];
    char subtitle[192];
    sulfur_graphics_geometry *quad;
    sulfur_graphics_geometry *cube;
    bool active;
} images_jpeg_demo;

typedef struct images_svg_demo {
    sulfur_visual *owned_artwork;
    const sulfur_visual *visual;
    const sulfur_svg *artwork;
    sulfur_svg *icon;
    sulfur_svg_information artwork_info;
    bool external_svg;
    bool has_ribbon;
    bool applied_stylesheet;
    char subtitle[192];
    sulfur_graphics_geometry *quad;
    sulfur_graphics_texture *icon_texture;
    sulfur_graphics_texture *artwork_texture;
    uint32_t artwork_width;
    uint32_t artwork_height;
    sulfur_graphics_texture *scale_textures[IMAGES_SVG_SCALES];
    uint32_t scale_widths[IMAGES_SVG_SCALES];
    uint32_t scale_heights[IMAGES_SVG_SCALES];
    sulfur_graphics_sprite_geometry *sprites[IMAGES_SVG_SPRITES];
    uint32_t sprite_width;
    uint32_t sprite_height;
    bool active;
} images_svg_demo;

typedef struct images_gallery {
    images_external_asset external;
    images_demo_kind selected;
    images_view_state view;
    images_png_demo png;
    images_jpeg_demo jpeg;
    images_svg_demo svg;
    sulfur_event_context *events;
    sulfur_event_loop *loop;
    sulfur_input_context *input;
    sulfur_window_context *windows;
    sulfur_window *window;
    sulfur_pane *layout_root;
    sulfur_pane *toolbar;
    sulfur_pane *scale_caption;
    sulfur_pane *comparison;
    sulfur_pane *rows[IMAGES_CARDS_PER_ROW];
    sulfur_pane *cards[IMAGES_CARD_COUNT];
    sulfur_graphics_context *graphics;
    sulfur_graphics_target *offscreen, *last_target;
    sulfur_ui_context *ui;
    sulfur_visual *arrows[2];
    sulfur_ui_button *prev_button;
    sulfur_ui_button *next_button;
    sulfur_ui_button *filter_button;
    sulfur_ui_slider *scale_slider;
    sulfur_ui_checkbox *edges_checkbox;
    sulfur_ui_checkbox *theme_checkbox;
    uint64_t window_id;
    uint32_t switch_count;
    bool headless;
    bool redraw, presented;
    sulfur_status pending_status;
} images_gallery;

const images_demo_entry *images_manifest(size_t *count);
bool images_find_demo(const char *name, images_demo_kind *out);
int images_parse_args(int argc, char **argv, images_options *options, FILE *out, FILE *err);
void images_print_usage(FILE *stream);
void images_print_list(FILE *stream);

void images_resolve_bundled_asset(const char *relative, char *out, size_t capacity);
void images_resolve_external_path(const char *input, char *out, size_t capacity);
sulfur_status images_external_load(const char *path, images_external_asset *asset, FILE *err);
void images_external_destroy(images_external_asset *asset);

sulfur_status images_create_unit_quad(sulfur_graphics_context *graphics, sulfur_graphics_geometry **quad);
sulfur_status images_draw_card_frame(sulfur_graphics_target *target, float x, float y,
    float width, float height, const char *label);
sulfur_status images_draw_checkerboard(sulfur_graphics_target *target, float x, float y,
    float width, float height, float tile);
sulfur_status images_draw_planar_quad(sulfur_graphics_target *target, sulfur_graphics_geometry *quad,
    sulfur_graphics_texture *texture, float center_x, float center_y, float width, float height,
    float angle, const sulfur_graphics_image_region *region, sulfur_graphics_filter filter,
    sulfur_graphics_color tint);
sulfur_status images_draw_sprite_slot(sulfur_graphics_target *target,
    sulfur_graphics_sprite_geometry *sprite, sulfur_graphics_texture *texture,
    uint32_t source_width, uint32_t source_height, float x, float y, float width, float height,
    sulfur_graphics_filter filter, bool draw_edges, const char *level_name);

sulfur_status images_png_prepare(sulfur_graphics_context *graphics, sulfur_window *window,
    const images_external_asset *external, images_demo_kind kind, images_png_demo *demo);
sulfur_status images_png_destroy(images_png_demo *demo);
sulfur_status images_png_sync(images_png_demo *demo, uint64_t now_ns);
sulfur_status images_png_draw(sulfur_graphics_target *target, const images_png_demo *demo,
    const images_view_state *view);

sulfur_status images_jpeg_prepare(sulfur_graphics_context *graphics,
    const images_external_asset *external, images_jpeg_demo *demo);
sulfur_status images_jpeg_destroy(images_jpeg_demo *demo);
sulfur_status images_jpeg_draw(sulfur_graphics_target *target, const images_jpeg_demo *demo,
    const images_view_state *view);

sulfur_status images_svg_prepare(sulfur_graphics_context *graphics,
    const images_external_asset *external, const images_view_state *view, images_svg_demo *demo);
sulfur_status images_svg_sync(sulfur_graphics_context *graphics,
    images_svg_demo *demo, const images_view_state *view);
sulfur_status images_svg_destroy(images_svg_demo *demo);
sulfur_status images_svg_draw(sulfur_graphics_target *target, const images_svg_demo *demo,
    const images_view_state *view);

sulfur_status images_gallery_init(images_gallery *gallery, const images_options *options, FILE *err);
sulfur_status images_gallery_select(images_gallery *gallery, images_demo_kind next);
sulfur_status images_gallery_render_frame(images_gallery *gallery);
sulfur_status images_gallery_destroy(images_gallery *gallery);
int images_run(int argc, char **argv);

#endif
