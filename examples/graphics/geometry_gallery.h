#ifndef SULFUR_EXAMPLES_GRAPHICS_GEOMETRY_GALLERY_H
#define SULFUR_EXAMPLES_GRAPHICS_GEOMETRY_GALLERY_H

#include <sulfur/event.h>
#include <sulfur/format/image.h>
#include <sulfur/mesh.h>
#include <sulfur/format/obj.h>
#include <sulfur/graphics.h>
#include <sulfur/graphics_mesh.h>
#include <sulfur/input.h>
#include <sulfur/math.h>
#include <sulfur/scene.h>
#include <sulfur/ui.h>
#include <sulfur/window.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

enum {
    GEOM_DEFAULT_WIDTH = 1140,
    GEOM_DEFAULT_HEIGHT = 860,
    GEOM_MIN_WIDTH = 860,
    GEOM_MIN_HEIGHT = 660,
    GEOM_HEADER_HEIGHT = 144,
    GEOM_CATEGORY_COUNT = 5,
    GEOM_DEMO_COUNT = 9,
    GEOM_SHARED_SHAPES = 3,
    GEOM_SHARED_MAPS = 6,
    GEOM_SHARED_MATERIALS = 12,
    GEOM_PRIMITIVE_SLOTS = 12,
    GEOM_CONSTRUCTION_MODELS = 5,
    GEOM_NORMAL_PANELS = 9,
    GEOM_SCENE_CARDS = 12,
    GEOM_SHADOW_OBJECTS = 5,
    GEOM_SHADOW_ATLAS_SIZE = 2048,
};

typedef enum geom_category {
    GEOM_CAT_GEOMETRY = 0,
    GEOM_CAT_NORMALS = 1,
    GEOM_CAT_MATERIALS = 2,
    GEOM_CAT_LIGHTING = 3,
    GEOM_CAT_SHADOWS = 4,
} geom_category;

typedef enum geom_demo_id {
    GEOM_DEMO_PRIMITIVES = 0,
    GEOM_DEMO_MESH_CONSTRUCTION = 1,
    GEOM_DEMO_NORMALS = 2,
    GEOM_DEMO_MATERIALS_TRADITIONAL = 3,
    GEOM_DEMO_MATERIALS_PBR = 4,
    GEOM_DEMO_LIGHTING_AREA = 5,
    GEOM_DEMO_LIGHTING_ENVIRONMENT = 6,
    GEOM_DEMO_LIGHTING_SCENE = 7,
    GEOM_DEMO_SHADOWS = 8,
} geom_demo_id;

typedef struct geom_demo_entry {
    geom_demo_id id;
    geom_category category;
    const char *slug;
    const char *category_name;
    const char *title;
    const char *summary;
} geom_demo_entry;

typedef struct geom_cli_options {
    const char *panorama_path;
    geom_demo_id initial_demo;
    bool demo_specified;
    bool headless;
    bool help;
    bool list;
    uint32_t max_frames;
} geom_cli_options;

typedef struct geom_shared {
    sulfur_graphics_geometry *shapes[GEOM_SHARED_SHAPES];
    sulfur_graphics_geometry *receiver;
    sulfur_graphics_geometry *plane_3d;
    sulfur_graphics_geometry *cube_non_indexed;
    sulfur_graphics_geometry *disk;
    sulfur_graphics_geometry * planar_quad;
    sulfur_graphics_texture *maps[GEOM_SHARED_MAPS];
    sulfur_graphics_texture *checker;
    sulfur_graphics_texture *cutout;
    sulfur_graphics_material materials[GEOM_SHARED_MATERIALS];
    bool initialized;
} geom_shared;

typedef struct geom_primitives_demo {
    sulfur_graphics_geometry *extra_primitives[9];
    sulfur_graphics_geometry *non_indexed_prism;
    sulfur_graphics_mesh *indexed_prism;
    uint32_t shading_mode;
    float roughness;
    bool active;
} geom_primitives_demo;

typedef struct geom_construction_demo {
    sulfur_graphics_mesh *meshes[GEOM_CONSTRUCTION_MODELS];
    sulfur_graphics_geometry *non_indexed_fan;
    bool unlit;
    bool disable_color_maps;
    float key_intensity;
    bool active;
} geom_construction_demo;

typedef struct geom_normal_panel {
    sulfur_pane *pane;
    sulfur_graphics_geometry *surface;
    sulfur_graphics_geometry *vectors;
    sulfur_window_rect bounds;
    const char *title;
    const char *description;
} geom_normal_panel;

typedef struct geom_normals_demo {
    geom_normal_panel panels[GEOM_NORMAL_PANELS];
    sulfur_pane *virtual_buffered;
    uint32_t layout_w;
    uint32_t layout_h;
    bool lit_mode;
    bool show_vectors;
    float stretch_x;
    float rotation_offset;
    bool active;
} geom_normals_demo;

typedef struct geom_materials_demo {
    sulfur_graphics_target *hdr_target;
    uint32_t shape_index;
    sulfur_graphics_tone_map tone_map;
    float spot_inner;
    float spot_outer;
    float spot_range;
    float roughness_bias;
    float metallic_bias;
    float exposure;
    bool fill_lights;
    bool pbr_mode;
    bool active;
} geom_materials_demo;

typedef struct geom_area_state {
    uint32_t sample_index;
    uint32_t shape_index;
    float dimension;
    float radiance;
    float light_x;
    float light_z;
    float angle;
    bool show_emitters;
    bool two_sided;
} geom_area_state;

typedef struct geom_env_state {
    sulfur_graphics_environment *environments[4];
    sulfur_graphics_target *shadow_atlas;
    uint32_t env_index;
    uint32_t preview_map;
    float angle;
    float intensity;
    float diffuse_strength;
    float specular_strength;
    float roughness_bias;
    float metallic_bias;
    float exposure;
    sulfur_graphics_tone_map tone_map;
    bool background;
    bool direct_spot;
    bool active;
} geom_env_state;

typedef struct geom_scene_lighting_demo {
    sulfur_scene *scene;
    sulfur_scene_instance *instance;
    sulfur_primitive_mesh *sphere;
    sulfur_obj *imported;
    sulfur_graphics_mesh *meshes[3];
    sulfur_graphics_mesh *variants[10];
    sulfur_graphics_environment *environment;
    sulfur_mesh_material material;
    sulfur_mesh_material pair_material;
    sulfur_mesh_section sections[2];
    sulfur_vec3f positions[9];
    sulfur_vec3f normals[9];
    uint32_t indices[9];
    uint32_t material_id;
    uint32_t light_id;
    uint32_t cards[GEOM_SCENE_CARDS];
    uint32_t lights[GEOM_SCENE_CARDS];
    uint32_t light_selection;
    uint32_t attenuation;
    uint32_t falloff;
    float inner_cone;
    float outer_cone;
    float intensity;
    float dimension;
    float light_x;
    float hue;
    float shine;
    float opacity;
    float emission;
    float diffuse_strength;
    float specular_strength;
    float roughness_bias;
    float metallic_bias;
    float angle;
    bool independent;
    bool background;
    bool disabled;
    bool dirty;
    bool active;
} geom_scene_lighting_demo;

typedef struct geom_shadows_demo {
    sulfur_graphics_target *atlas;
    bool shadows_enabled;
    bool cast_cube;
    bool receive_floor;
    bool atlas_visible;
    bool invalidate;
    bool lights[3];
    uint32_t light_preset;
    uint32_t quality_preset;
    uint32_t resolution;
    uint32_t radius;
    uint32_t cascades;
    float depth_bias;
    float normal_bias;
    float light_x;
    float light_angle;
    sulfur_graphics_shadow_update update;
    bool active;
} geom_shadows_demo;

typedef struct geom_gallery {
    char panorama_resolved[4096];
    bool has_panorama;
    geom_demo_id selected;
    float width;
    float height;
    float display_scale;
    float yaw;
    float pitch;
    float time;
    bool paused;
    bool headless;
    bool redraw;
    uint32_t switch_count;
    sulfur_status pending_status;

    geom_shared shared;
    geom_primitives_demo primitives;
    geom_construction_demo construction;
    geom_normals_demo normals;
    geom_materials_demo materials;
    geom_area_state area;
    geom_env_state env;
    geom_scene_lighting_demo scene_lighting;
    geom_shadows_demo shadows;

    sulfur_event_context *events;
    sulfur_event_loop *loop;
    sulfur_input_context *input;
    sulfur_window_context *windows;
    sulfur_window *window;
    sulfur_pane *pane;
    sulfur_graphics_context *graphics;
    sulfur_graphics_target *offscreen;
    uint64_t window_id;

    sulfur_ui_context *ui;
    sulfur_visual *arrows[2];
    sulfur_ui_button *prev_button;
    sulfur_ui_button *next_button;
    sulfur_ui_button *category_buttons[GEOM_CATEGORY_COUNT];
    sulfur_ui_button *reset_button;
    sulfur_ui_button *option_a_button;
    sulfur_ui_button *option_b_button;
    sulfur_ui_slider *slider_a;
    sulfur_ui_slider *slider_b;
    sulfur_ui_checkbox *check_a;
    sulfur_ui_checkbox *check_b;
    char slider_a_label[48];
    char slider_b_label[48];
    char subtitle[240];
    bool suppress_ui_events;
} geom_gallery;

const geom_demo_entry *geom_manifest(size_t *count);
const char *geom_category_label(geom_category cat);
geom_demo_id geom_first_demo_in_category(geom_category cat);
bool geom_find_demo(const char *name, geom_demo_id *out);
void geom_print_usage(FILE *stream);
void geom_print_list(FILE *stream);
int geom_parse_args(int argc, char **argv, geom_cli_options *options, FILE *out, FILE *err);

void geom_resolve_external_path(const char *input, char *out, size_t capacity);
sulfur_status geom_upload_primitive_view(sulfur_graphics_context *graphics,
    const sulfur_geometry_view *geometry, sulfur_graphics_geometry **out);
sulfur_mat4f geom_viewport_matrix(float x, float y, float w, float h,
    float total_width, float total_height);
sulfur_status geom_draw_card_box(sulfur_graphics_target *target,
    float x, float y, float w, float h, const char *title, const char *footer);

sulfur_status geom_shared_init(sulfur_graphics_context *graphics, geom_shared *shared);
sulfur_status geom_shared_destroy(geom_shared *shared);

sulfur_status geom_primitives_prepare(sulfur_graphics_context *graphics, geom_primitives_demo *demo);
sulfur_status geom_primitives_destroy(geom_primitives_demo *demo);
sulfur_status geom_primitives_draw(sulfur_graphics_target *target, const geom_shared *shared,
    const geom_primitives_demo *demo, float width, float height, float yaw, float pitch, float time);

sulfur_status geom_construction_prepare(sulfur_graphics_context *graphics,
    geom_construction_demo *demo);
sulfur_status geom_construction_destroy(geom_construction_demo *demo);
sulfur_status geom_construction_draw(sulfur_graphics_target *target,
    const geom_construction_demo *demo, float width, float height, float yaw, float time);

sulfur_status geom_normals_prepare(sulfur_graphics_context *graphics, sulfur_window *window,
    bool headless, uint32_t width, uint32_t height, geom_normals_demo *demo);
sulfur_status geom_normals_resize(sulfur_window *window, uint32_t width, uint32_t height,
    geom_normals_demo *demo);
sulfur_status geom_normals_prepare_offscreen(geom_normals_demo *demo, float time);
sulfur_status geom_normals_draw_panes(geom_normals_demo *demo, float time);
sulfur_status geom_normals_draw_headless(sulfur_graphics_target *target,
    const geom_shared *shared, const geom_normals_demo *demo, float width, float height, float time);
sulfur_status geom_normals_destroy(geom_normals_demo *demo);

sulfur_status geom_materials_prepare(sulfur_graphics_context *graphics, bool pbr_mode,
    bool headless, geom_materials_demo *demo);
sulfur_status geom_materials_prepare_hdr(sulfur_graphics_context *graphics, const geom_shared *shared,
    geom_materials_demo *demo, float yaw, float pitch, float time, bool headless);
sulfur_status geom_materials_draw(sulfur_graphics_target *target, const geom_shared *shared,
    const geom_materials_demo *demo, float width, float height, float yaw, float pitch, float time);
sulfur_status geom_materials_destroy(geom_materials_demo *demo);

void geom_area_init_defaults(geom_area_state *state);
sulfur_status geom_area_draw(sulfur_graphics_target *target, const geom_shared *shared,
    const geom_area_state *state, float width, float height, float roughness_bias,
    float metallic_bias, float exposure, sulfur_graphics_tone_map tone_map, float time);

sulfur_status geom_env_prepare(sulfur_graphics_context *graphics, const char *panorama_path,
    geom_env_state *state);
sulfur_status geom_env_prepare_shadows(const geom_shared *shared, geom_env_state *state,
    sulfur_graphics_shadow_view *shadow_out, sulfur_graphics_texture **atlas_tex_out);
sulfur_status geom_env_draw(sulfur_graphics_target *target, const geom_shared *shared,
    const geom_env_state *state, const sulfur_graphics_shadow_view *shadow_view,
    sulfur_graphics_texture *atlas_tex, float width, float height);
sulfur_status geom_env_destroy(geom_env_state *state);

sulfur_status geom_scene_lighting_prepare(sulfur_graphics_context *graphics,
    geom_scene_lighting_demo *demo);
sulfur_status geom_scene_lighting_apply(geom_scene_lighting_demo *demo);
sulfur_status geom_scene_lighting_draw(sulfur_graphics_target *target,
    const geom_scene_lighting_demo *demo, float width, float height);
sulfur_status geom_scene_lighting_destroy(geom_scene_lighting_demo *demo);

void geom_shadows_init_defaults(geom_shadows_demo *demo);
sulfur_status geom_shadows_prepare(sulfur_graphics_context *graphics, geom_shadows_demo *demo);
sulfur_status geom_shadows_render_atlas(sulfur_graphics_context *graphics, const geom_shared *shared,
    geom_shadows_demo *demo, float width, float height, float time,
    sulfur_graphics_light lights_out[4], sulfur_graphics_shadow_view views_out[11],
    size_t *view_count_out, sulfur_mat4f *view_mat_out, sulfur_mat4f *proj_mat_out);
sulfur_status geom_shadows_draw(sulfur_graphics_target *target, const geom_shared *shared,
    const geom_shadows_demo *demo, const sulfur_graphics_light lights[4],
    const sulfur_graphics_shadow_view *views, size_t view_count,
    sulfur_mat4f view_mat, sulfur_mat4f proj_mat, float width, float height, float time);
sulfur_status geom_shadows_destroy(geom_shadows_demo *demo);

sulfur_status geom_gallery_init(geom_gallery *gallery, const geom_cli_options *options, FILE *err);
sulfur_status geom_gallery_select(geom_gallery *gallery, geom_demo_id next);
sulfur_status geom_gallery_render_frame(geom_gallery *gallery);
sulfur_status geom_gallery_destroy(geom_gallery *gallery);
int geom_run(int argc, char **argv);

#endif
