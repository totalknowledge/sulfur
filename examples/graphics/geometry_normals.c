#define _POSIX_C_SOURCE 200809L

#include "examples/graphics/geometry_gallery.h"

#include <math.h>
#include <string.h>

enum { SPHERE_SIDES = 14, SPHERE_RINGS = 8, DRUM_SIDES = 6 };

typedef struct raw_normal_mesh {
    sulfur_vec3f positions[128];
    uint32_t indices[768];
    uint32_t faces[256];
    uint32_t vertex_count;
    uint32_t index_count;
} raw_normal_mesh;

static const sulfur_graphics_color card_bg = {.10f, .15f, .24f, 1.f};
static const sulfur_graphics_color ink_color = {.94f, .97f, 1.f, 1.f};
static const sulfur_graphics_color muted_color = {.61f, .72f, .85f, 1.f};

static void add_tri(raw_normal_mesh *mesh, uint32_t a, uint32_t b, uint32_t c, uint32_t face)
{
    mesh->faces[mesh->index_count / 3U] = face;
    mesh->indices[mesh->index_count++] = a;
    mesh->indices[mesh->index_count++] = b;
    mesh->indices[mesh->index_count++] = c;
}

static void build_cube(raw_normal_mesh *mesh)
{
    static const sulfur_vec3f positions[] = {
        {-0.64f, -0.64f, -0.64f}, {0.64f, -0.64f, -0.64f},
        {0.64f, 0.64f, -0.64f}, {-0.64f, 0.64f, -0.64f},
        {-0.64f, -0.64f, 0.64f}, {0.64f, -0.64f, 0.64f},
        {0.64f, 0.64f, 0.64f}, {-0.64f, 0.64f, 0.64f},
    };
    static const uint32_t faces[][4] = {
        {0U, 3U, 2U, 1U}, {4U, 5U, 6U, 7U}, {0U, 4U, 7U, 3U},
        {1U, 2U, 6U, 5U}, {0U, 1U, 5U, 4U}, {3U, 7U, 6U, 2U},
    };
    memcpy(mesh->positions, positions, sizeof(positions));
    mesh->vertex_count = 8U;
    for (uint32_t i = 0U; i < 6U; ++i) {
        add_tri(mesh, faces[i][0], faces[i][1], faces[i][2], i);
        add_tri(mesh, faces[i][0], faces[i][2], faces[i][3], i);
    }
}

static void add_ring(raw_normal_mesh *mesh, uint32_t sides, float height, float radius)
{
    for (uint32_t j = 0U; j < sides; ++j) {
        const float angle = (2.0f * SULFUR_MATH_PI_F32) * (float)j / (float)sides;
        mesh->positions[mesh->vertex_count++] =
            (sulfur_vec3f){radius * cosf(angle), height, radius * sinf(angle)};
    }
}

static void connect_rings(raw_normal_mesh *mesh, uint32_t sides, uint32_t ring_count,
    bool polygon_faces)
{
    const uint32_t bottom = mesh->vertex_count - 1U;
    uint32_t face = 0U;
    for (uint32_t j = 0U; j < sides; ++j) {
        const uint32_t next = (j + 1U) % sides;
        add_tri(mesh, 0U, 1U + next, 1U + j, polygon_faces ? 0U : face++);
        add_tri(mesh, bottom, bottom - sides + j, bottom - sides + next,
            polygon_faces ? 1U : face++);
    }
    if (polygon_faces) {
        face = 2U;
    }
    for (uint32_t i = 0U; i + 1U < ring_count; ++i) {
        const uint32_t start = 1U + i * sides;
        for (uint32_t j = 0U; j < sides; ++j) {
            const uint32_t next = (j + 1U) % sides;
            const uint32_t current = start + j;
            const uint32_t neighbor = start + next;
            add_tri(mesh, current, neighbor, current + sides, face);
            if (!polygon_faces) {
                ++face;
            }
            add_tri(mesh, neighbor, neighbor + sides, current + sides, face++);
        }
    }
}

static void build_sphere(raw_normal_mesh *mesh)
{
    const float radius = .89f;
    mesh->positions[mesh->vertex_count++] = (sulfur_vec3f){0.f, radius, 0.f};
    for (uint32_t i = 1U; i <= SPHERE_RINGS; ++i) {
        const float angle = SULFUR_MATH_PI_F32 * (float)i / (float)(SPHERE_RINGS + 1U);
        add_ring(mesh, SPHERE_SIDES, radius * cosf(angle), radius * sinf(angle));
    }
    mesh->positions[mesh->vertex_count++] = (sulfur_vec3f){0.f, -radius, 0.f};
    connect_rings(mesh, SPHERE_SIDES, SPHERE_RINGS, false);
}

static void build_drum(raw_normal_mesh *mesh)
{
    mesh->positions[mesh->vertex_count++] = (sulfur_vec3f){0.f, .72f, 0.f};
    add_ring(mesh, DRUM_SIDES, .72f, .60f);
    add_ring(mesh, DRUM_SIDES, .38f, .99f);
    add_ring(mesh, DRUM_SIDES, -.38f, .99f);
    add_ring(mesh, DRUM_SIDES, -.72f, .60f);
    mesh->positions[mesh->vertex_count++] = (sulfur_vec3f){0.f, -.72f, 0.f};
    connect_rings(mesh, DRUM_SIDES, 4U, true);
}

static void pack_vec3(float *data, sulfur_vec3f point)
{
    data[0] = point.x;
    data[1] = point.y;
    data[2] = point.z;
}

static sulfur_status upload_normal_surface(sulfur_graphics_context *graphics,
    const raw_normal_mesh *mesh, bool analytic, bool smooth, double crease,
    sulfur_graphics_geometry **geometry)
{
    sulfur_surface_normals generated = {0};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (!analytic) {
        const sulfur_surface_normal_description desc = {
            .positions = mesh->positions,
            .vertex_count = mesh->vertex_count,
            .indices = mesh->indices,
            .index_count = mesh->index_count,
            .face_ids = mesh->faces,
            .smooth = smooth,
            .crease_radians = crease,
        };
        status = sulfur_surface_normals_generate(&desc, &generated);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    const uint32_t count = analytic ? mesh->vertex_count : generated.vertex_count;
    float positions[sizeof(mesh->indices) / sizeof(mesh->indices[0]) * 3U];
    float normals[sizeof(mesh->indices) / sizeof(mesh->indices[0]) * 3U];
    for (uint32_t i = 0U; i < count; ++i) {
        const sulfur_vec3f pos = mesh->positions[analytic ? i : generated.source_vertices[i]];
        pack_vec3(positions + i * 3U, pos);
        if (analytic) {
            sulfur_vec3f unit = pos;
            (void)sulfur_vec3f_normalize(pos, &unit);
            pack_vec3(normals + i * 3U, unit);
        } else {
            pack_vec3(normals + i * 3U, generated.normals[i]);
        }
    }
    const sulfur_graphics_geometry_description desc = {
        .positions = positions,
        .position_components = 3U,
        .vertex_count = count,
        .normals = normals,
        .indices = analytic ? mesh->indices : generated.indices,
        .index_count = mesh->index_count,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    status = sulfur_graphics_geometry_create(graphics, &desc, geometry);
    sulfur_surface_normals_destroy(&generated);
    return status;
}

static sulfur_status upload_face_vectors(sulfur_graphics_context *graphics,
    const raw_normal_mesh *mesh, sulfur_graphics_geometry **geometry)
{
    float positions[6U * 6U];
    for (uint32_t face = 0U; face < 6U; ++face) {
        const uint32_t start = face * 6U;
        sulfur_vec3f corners[3];
        sulfur_vec3f center = {0};
        for (uint32_t i = 0U; i < 6U; ++i) {
            const sulfur_vec3f point = mesh->positions[mesh->indices[start + i]];
            center = sulfur_vec3f_add(center, point);
            if (i < 3U) {
                corners[i] = point;
            }
        }
        center = sulfur_vec3f_scale(center, 1.0f / 6.0f);
        sulfur_vec3f normal;
        const sulfur_status status = sulfur_face_normal_f32(corners, 3U, &normal);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        pack_vec3(positions + start, sulfur_vec3f_add(center, sulfur_vec3f_scale(normal, .015f)));
        pack_vec3(positions + start + 3U, sulfur_vec3f_add(center, sulfur_vec3f_scale(normal, .39f)));
    }
    const sulfur_graphics_geometry_description desc = {
        .positions = positions,
        .position_components = 3U,
        .vertex_count = 12U,
        .topology = SULFUR_GRAPHICS_LINES,
    };
    return sulfur_graphics_geometry_create(graphics, &desc, geometry);
}

static void compute_panel_bounds(uint32_t width, uint32_t height,
    sulfur_window_rect bounds_out[GEOM_NORMAL_PANELS])
{
    const uint32_t padding = 18U;
    const uint32_t gutter = 10U;
    const uint32_t top = (uint32_t)GEOM_HEADER_HEIGHT;
    const uint32_t cell_w = width > 2U * padding + 2U * gutter ?
        (width - 2U * padding - 2U * gutter) / 3U : 64U;
    const uint32_t cell_h = height > top + 16U + 2U * gutter ?
        (height - top - 16U - 2U * gutter) / 3U : 48U;
    for (size_t i = 0U; i < GEOM_NORMAL_PANELS; ++i) {
        bounds_out[i] = (sulfur_window_rect){
            .x = (int32_t)(padding + (i % 3U) * (cell_w + gutter)),
            .y = (int32_t)(top + (i / 3U) * (cell_h + gutter)),
            .width = cell_w > 0U ? cell_w : 1U,
            .height = cell_h > 0U ? cell_h : 1U,
        };
    }
}

sulfur_status geom_normals_resize(sulfur_window *window, uint32_t width, uint32_t height,
    geom_normals_demo *demo)
{
    sulfur_window_rect rects[GEOM_NORMAL_PANELS];
    compute_panel_bounds(width, height, rects);
    demo->layout_w = width;
    demo->layout_h = height;

    for (size_t i = 0U; i < GEOM_NORMAL_PANELS; ++i) {
        demo->panels[i].bounds = rects[i];
        if (window != NULL) {
            sulfur_status status;
            if (demo->panels[i].pane == NULL) {
                const sulfur_pane_configuration cfg = {
                    .bounds = rects[i],
                    .stacking_order = (int32_t)i + 1,
                    .visible = true,
                    .buffered = (i == 8U),
                };
                status = sulfur_pane_create(window, &cfg, &demo->panels[i].pane);
            } else {
                status = sulfur_pane_set_bounds(demo->panels[i].pane, &rects[i]);
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status geom_normals_prepare(sulfur_graphics_context *graphics, sulfur_window *window,
    bool headless, uint32_t width, uint32_t height, geom_normals_demo *demo)
{
    static const struct {
        const char *title;
        const char *description;
    } info[GEOM_NORMAL_PANELS] = {
        {"Flat cube", "One direction per polygon face"},
        {"Smooth sphere", "Area-weighted vertex normals"},
        {"Faceted sphere", "Same mesh with flat normals"},
        {"Crease: 0 deg", "Sharp edges between faces"},
        {"Crease: 42 deg", "Smooth bevels, sharp bands"},
        {"Crease: 110 deg", "Smoothing across all shared edges"},
        {"Explicit normals", "Object-space radial directions"},
        {"Nonuniform scale", "Inverse transpose follows model"},
        {"Face normal vectors", "Buffered pane + line geometry"},
    };

    *demo = (geom_normals_demo){
        .show_vectors = true,
        .stretch_x = 1.26f,
    };
    for (size_t i = 0U; i < GEOM_NORMAL_PANELS; ++i) {
        demo->panels[i].title = info[i].title;
        demo->panels[i].description = info[i].description;
    }

    raw_normal_mesh box = {0};
    raw_normal_mesh ball = {0};
    raw_normal_mesh bevel = {0};
    build_cube(&box);
    build_sphere(&ball);
    build_drum(&bevel);

    const double maximum = SULFUR_MATH_PI_F64;
    const double crease[3] = {0.0, 42.0 * maximum / 180.0, 110.0 * maximum / 180.0};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < GEOM_NORMAL_PANELS && status == SULFUR_STATUS_SUCCESS; ++i) {
        const raw_normal_mesh *mesh = (i == 0U || i == 8U) ? &box :
            (i >= 3U && i <= 5U) ? &bevel : &ball;
        const bool smooth = (i == 1U || i == 7U || mesh == &bevel);
        status = upload_normal_surface(graphics, mesh, i == 6U, smooth,
            mesh == &bevel ? crease[i - 3U] : maximum, &demo->panels[i].surface);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = upload_face_vectors(graphics, &box, &demo->panels[8].vectors);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = geom_normals_resize(window, width, height, demo);
    }
    if (status == SULFUR_STATUS_SUCCESS && headless) {
        const sulfur_window_rect r = demo->panels[8].bounds;
        status = sulfur_pane_create_virtual(graphics, r.width, r.height, &demo->virtual_buffered);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        demo->active = true;
    } else {
        (void)geom_normals_destroy(demo);
    }
    return status;
}

static sulfur_status draw_normal_panel_contents(sulfur_graphics_target *target,
    const geom_normals_demo *demo, size_t index, float x, float y, float w, float h,
    float target_w, float target_h, float time, bool clear_card)
{
    const geom_normal_panel *panel = &demo->panels[index];
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (clear_card) {
        status = sulfur_graphics_clear(target, card_bg);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_orthographic(target, 0.f, w, 0.f, h);
        }
    } else {
        status = sulfur_graphics_fill_rounded_rect(target, x, y, w, h, 8.f, card_bg);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, panel->title, x + 12.f, y + 22.f, 15.5f,
            w - 24.f, ink_color);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, panel->description, x + 12.f, y + h - 10.f,
            12.f, w - 24.f, muted_color);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    const float angle = time + demo->rotation_offset;
    const sulfur_mat4f scale_mat = index == 7U ?
        sulfur_transform_scale_f32(
            (sulfur_vec3f){demo->stretch_x + .12f * sinf(angle), .62f, .93f}) :
        sulfur_mat4f_identity();
    const sulfur_mat4f model = sulfur_transform_compose_f32(
        sulfur_transform_rotate_y_f32(angle * .63f + .55f),
        sulfur_transform_compose_f32(sulfur_transform_rotate_x_f32(.29f), scale_mat));
    const sulfur_mat4f view = sulfur_transform_translation_f32(
        (sulfur_vec3f){0.f, -.08f, -4.45f});
    sulfur_mat4f proj;
    status = sulfur_transform_perspective_f32(.64f, w / h, .1f, 20.f, &proj);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (!clear_card) {
        proj = sulfur_transform_compose_f32(
            geom_viewport_matrix(x, y, w, h, target_w, target_h), proj);
    }

    const sulfur_graphics_depth_state depth = {.test = true, .write = true};
    if (!demo->lit_mode) {
        status = sulfur_graphics_draw_spatial_normals(target, panel->surface,
            model, view, proj, depth);
    } else {
        sulfur_graphics_material mat;
        (void)sulfur_graphics_material_init(&mat, SULFUR_GRAPHICS_SHADING_TRADITIONAL);
        mat.diffuse = (sulfur_vec3f){.58f, .78f, .96f};
        mat.properties.traditional.specular = (sulfur_vec3f){.90f, .92f, .96f};
        mat.properties.traditional.shininess = .68f;
        const sulfur_graphics_light lights[] = {
            {
                .type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL,
                .enabled = true,
                .color = {1.f, .95f, .88f},
                .direction = {-.55f, -.65f, -1.f},
                .intensity = 1.15f,
            },
            {
                .type = SULFUR_GRAPHICS_LIGHT_AMBIENT,
                .enabled = true,
                .color = {.72f, .82f, 1.f},
                .intensity = .35f,
            },
        };
        status = sulfur_graphics_draw_spatial_material_lights(target, panel->surface,
            &mat, lights, 2U, model, view, proj, depth);
    }

    if (status == SULFUR_STATUS_SUCCESS && demo->show_vectors &&
        (index == 8U || index == 0U) && demo->panels[8].vectors != NULL) {
        status = sulfur_graphics_draw_spatial(target, demo->panels[8].vectors,
            (sulfur_graphics_color){1.f, .94f, .54f, 1.f}, model, view, proj,
            (sulfur_graphics_depth_state){.test = true});
    }
    return status;
}

sulfur_status geom_normals_prepare_offscreen(geom_normals_demo *demo, float time)
{
    if (demo->virtual_buffered == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_graphics_target *vtarget = NULL;
    sulfur_status status = sulfur_pane_frame_begin(demo->virtual_buffered, &vtarget);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_window_rect r = demo->panels[8].bounds;
    status = draw_normal_panel_contents(vtarget, demo, 8U, 0.f, 0.f,
        (float)r.width, (float)r.height, (float)r.width, (float)r.height, time, true);
    const sulfur_status end = sulfur_pane_frame_end(demo->virtual_buffered);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

sulfur_status geom_normals_draw_panes(geom_normals_demo *demo, float time)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < GEOM_NORMAL_PANELS && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_graphics_target *target = NULL;
        status = sulfur_pane_frame_begin(demo->panels[i].pane, &target);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        const float w = (float)demo->panels[i].bounds.width;
        const float h = (float)demo->panels[i].bounds.height;
        status = draw_normal_panel_contents(target, demo, i, 0.f, 0.f, w, h, w, h, time, true);
        const sulfur_status end = sulfur_pane_frame_end(demo->panels[i].pane);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    return status;
}

sulfur_status geom_normals_draw_headless(sulfur_graphics_target *target,
    const geom_shared *shared, const geom_normals_demo *demo, float width, float height, float time)
{
    sulfur_window_rect rects[GEOM_NORMAL_PANELS];
    compute_panel_bounds((uint32_t)width, (uint32_t)height, rects);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < GEOM_NORMAL_PANELS && status == SULFUR_STATUS_SUCCESS; ++i) {
        const float x = (float)rects[i].x;
        const float y = (float)rects[i].y;
        const float w = (float)rects[i].width;
        const float h = (float)rects[i].height;
        if (i == 8U && demo->virtual_buffered != NULL) {
            sulfur_graphics_texture *vtex = NULL;
            status = sulfur_pane_get_texture(demo->virtual_buffered, &vtex);
            if (status == SULFUR_STATUS_SUCCESS) {
                const sulfur_mat4f placement = sulfur_transform_compose_f32(
                    sulfur_transform_translation_f32((sulfur_vec3f){x, y, 0.f}),
                    sulfur_transform_scale_f32((sulfur_vec3f){w, h, 1.f}));
                status = sulfur_graphics_set_mapping(target, placement);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_graphics_draw_textured(target, shared->planar_quad, vtex, NULL,
                        SULFUR_GRAPHICS_FILTER_LINEAR, (sulfur_graphics_color){1.f, 1.f, 1.f, 1.f});
                }
                const sulfur_status reset = sulfur_graphics_set_mapping(target,
                    sulfur_mat4f_identity());
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = reset;
                }
            }
        } else {
            status = sulfur_graphics_set_clip(target, x, y, w, h);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = draw_normal_panel_contents(target, demo, i, x, y, w, h,
                    width, height, time, false);
            }
            const sulfur_status reset = sulfur_graphics_set_clip(target, 0.f, 0.f, width, height);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = reset;
            }
        }
    }
    return status;
}

sulfur_status geom_normals_destroy(geom_normals_demo *demo)
{
    for (size_t i = 0U; i < GEOM_NORMAL_PANELS; ++i) {
        if (demo->panels[i].pane != NULL) {
            (void)sulfur_pane_invalidate(demo->panels[i].pane);
            sulfur_pane_destroy(demo->panels[i].pane);
            demo->panels[i].pane = NULL;
        }
    }
    if (demo->virtual_buffered != NULL) {
        sulfur_pane_destroy(demo->virtual_buffered);
        demo->virtual_buffered = NULL;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < GEOM_NORMAL_PANELS; ++i) {
        if (demo->panels[i].surface != NULL) {
            const sulfur_status end = sulfur_graphics_geometry_destroy(demo->panels[i].surface);
            demo->panels[i].surface = NULL;
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
        if (demo->panels[i].vectors != NULL) {
            const sulfur_status end = sulfur_graphics_geometry_destroy(demo->panels[i].vectors);
            demo->panels[i].vectors = NULL;
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
    }
    demo->active = false;
    return status;
}
