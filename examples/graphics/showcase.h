#ifndef SULFUR_GRAPHICS_SHOWCASE_H
#define SULFUR_GRAPHICS_SHOWCASE_H

#include <sulfur/graphics.h>
#include <sulfur/window.h>

typedef struct showcase_frame {
    sulfur_graphics_context *graphics;
    sulfur_window *window;
    sulfur_event_loop *loop;
    sulfur_graphics_target *target;
    sulfur_window_information window_info;
    uint32_t width, height, number, top;
    const char *font_path;
    double elapsed;
    float retention;
    sulfur_window_decoration_mode decoration;
} showcase_frame;

typedef struct showcase_demo {
    sulfur_status (*open)(const showcase_frame *frame, unsigned mode, void **state);
    sulfur_status (*prepare)(void *state, const showcase_frame *frame);
    sulfur_status (*draw)(void *state, const showcase_frame *frame);
    sulfur_status (*draw_panes)(void *state, const showcase_frame *frame);
    sulfur_status (*close)(void *state);
    sulfur_event_flow (*input)(const void *event, void *state);
} showcase_demo;

sulfur_status showcase_create_pane(const showcase_frame *frame, const sulfur_pane_configuration *config,
    uint32_t width, uint32_t height, sulfur_pane **pane);
sulfur_status showcase_position_pane(const showcase_frame *frame, sulfur_pane *pane, sulfur_window_rect bounds,
    uint32_t width, uint32_t height);

extern const showcase_demo showcase_graphics_demo;
extern const showcase_demo showcase_charts;
extern const showcase_demo showcase_dimensions;
extern const showcase_demo showcase_panes;
extern const showcase_demo showcase_buffered_panes;
extern const showcase_demo showcase_hybrid;
extern const showcase_demo showcase_text;
extern const showcase_demo showcase_virtual_pane;
extern const showcase_demo showcase_coordinates;
extern const showcase_demo showcase_pane_coordinates;
extern const showcase_demo showcase_sprite_geometry;
extern const showcase_demo showcase_textures;
extern const showcase_demo showcase_occurrences;
extern const showcase_demo showcase_geometry;
extern const showcase_demo showcase_spatial;
extern const showcase_demo showcase_polygons;
extern const showcase_demo showcase_balls;
extern const showcase_demo showcase_window;
extern const showcase_demo showcase_native;
extern const showcase_demo showcase_shader_resources;
extern const showcase_demo showcase_particles;
extern const showcase_demo showcase_post_processing;

#endif
