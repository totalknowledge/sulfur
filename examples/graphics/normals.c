#define _POSIX_C_SOURCE 200809L

#include <sulfur/math/arithmetic.h>
#include <sulfur/graphics.h>
#include <sulfur/window.h>

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { PANEL_COUNT = 9, SPHERE_SIDES = 14, SPHERE_RINGS = 8, DRUM_SIDES = 6 };

typedef struct demo_mesh {
    sulfur_vec3f positions[128];
    uint32_t indices[768];
    uint32_t faces[256];
    uint32_t vertex_count;
    uint32_t index_count;
} demo_mesh;

typedef struct panel {
    sulfur_pane *pane;
    sulfur_graphics_geometry *surface;
    sulfur_graphics_geometry *vectors;
    sulfur_window_rect bounds;
    const char *title;
    const char *description;
} panel;

static const sulfur_graphics_color base = {.red = .06f, .green = .09f, .blue = .15f, .alpha = 1};
static const sulfur_graphics_color card = {.red = .10f, .green = .15f, .blue = .24f, .alpha = 1};
static const sulfur_graphics_color ink = {.red = .94f, .green = .97f, .blue = 1, .alpha = 1};
static const sulfur_graphics_color muted = {.red = .61f, .green = .72f, .blue = .85f, .alpha = 1};

static void triangle(demo_mesh *mesh, uint32_t a, uint32_t b, uint32_t c, uint32_t face)
{
    mesh->faces[mesh->index_count / 3U] = face;
    mesh->indices[mesh->index_count++] = a;
    mesh->indices[mesh->index_count++] = b;
    mesh->indices[mesh->index_count++] = c;
}

static void cube(demo_mesh *mesh)
{
    const sulfur_vec3f positions[] = {
        {-0.64f,-0.64f,-0.64f}, {0.64f,-0.64f,-0.64f}, {0.64f,0.64f,-0.64f}, {-0.64f,0.64f,-0.64f},
        {-0.64f,-0.64f,0.64f}, {0.64f,-0.64f,0.64f}, {0.64f,0.64f,0.64f}, {-0.64f,0.64f,0.64f},
    };
    const uint32_t faces[][4] = {
        {0,3,2,1}, {4,5,6,7}, {0,4,7,3}, {1,2,6,5}, {0,1,5,4}, {3,7,6,2},
    };
    memcpy(mesh->positions, positions, sizeof positions);
    mesh->vertex_count = 8U;
    for (uint32_t i = 0U; i < 6U; ++i) {
        triangle(mesh, faces[i][0], faces[i][1], faces[i][2], i);
        triangle(mesh, faces[i][0], faces[i][2], faces[i][3], i);
    }
}

static void ring(demo_mesh *mesh, uint32_t sides, float height, float radius)
{
    for (uint32_t j = 0U; j < sides; ++j) {
        float angle = (2.0f * SULFUR_MATH_PI_F32) * (float)j / (float)sides;
        mesh->positions[mesh->vertex_count++] =
            (sulfur_vec3f){radius * cosf(angle), height, radius * sinf(angle)};
    }
}

static void connect_rings(demo_mesh *mesh, uint32_t sides, uint32_t ring_count, bool polygon_faces)
{
    const uint32_t bottom = mesh->vertex_count - 1U;
    uint32_t face = 0U;
    for (uint32_t j = 0U; j < sides; ++j) {
        uint32_t next = (j + 1U) % sides;
        triangle(mesh, 0U, 1U + next, 1U + j, polygon_faces ? 0U : face++);
        triangle(mesh, bottom, bottom - sides + j, bottom - sides + next, polygon_faces ? 1U : face++);
    }
    if (polygon_faces) {
        face = 2U;
    }
    for (uint32_t i = 0U; i + 1U < ring_count; ++i) {
        uint32_t start = 1U + i * sides;
        for (uint32_t j = 0U; j < sides; ++j) {
            uint32_t next = (j + 1U) % sides;
            uint32_t current = start + j;
            uint32_t neighbor = start + next;
            triangle(mesh, current, neighbor, current + sides, face);
            if (!polygon_faces) {
                ++face;
            }
            triangle(mesh, neighbor, neighbor + sides, current + sides, face++);
        }
    }
}

static void sphere(demo_mesh *mesh)
{
    const float radius = .89f;
    mesh->positions[mesh->vertex_count++] = (sulfur_vec3f){0, radius, 0};
    for (uint32_t i = 1U; i <= SPHERE_RINGS; ++i) {
        float angle = SULFUR_MATH_PI_F32 * (float)i / (float)(SPHERE_RINGS + 1U);
        ring(mesh, SPHERE_SIDES, radius * cosf(angle), radius * sinf(angle));
    }
    mesh->positions[mesh->vertex_count++] = (sulfur_vec3f){0, -radius, 0};
    connect_rings(mesh, SPHERE_SIDES, SPHERE_RINGS, false);
}

static void drum(demo_mesh *mesh)
{
    mesh->positions[mesh->vertex_count++] = (sulfur_vec3f){0, .72f, 0};
    ring(mesh, DRUM_SIDES, .72f, .60f);
    ring(mesh, DRUM_SIDES, .38f, .99f);
    ring(mesh, DRUM_SIDES, -.38f, .99f);
    ring(mesh, DRUM_SIDES, -.72f, .60f);
    mesh->positions[mesh->vertex_count++] = (sulfur_vec3f){0, -.72f, 0};
    connect_rings(mesh, DRUM_SIDES, 4U, true);
}

static void pack(float *data, sulfur_vec3f point)
{
    data[0] = point.x;
    data[1] = point.y;
    data[2] = point.z;
}

static sulfur_status upload_surface(sulfur_graphics_context *graphics, const demo_mesh *mesh,
    bool analytic, bool smooth, double crease, sulfur_graphics_geometry **geometry)
{
    sulfur_surface_normals generated = {0};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (!analytic) {
        const sulfur_surface_normal_desc desc = {
            .positions = mesh->positions, .vertex_count = mesh->vertex_count,
            .indices = mesh->indices, .index_count = mesh->index_count, .face_ids = mesh->faces,
            .smooth = smooth, .crease_radians = crease,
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
        const sulfur_vec3f position = mesh->positions[analytic ? i : generated.source_vertices[i]];
        pack(positions + i * 3U, position);
        pack(normals + i * 3U, analytic ? position : generated.normals[i]);
    }
    const sulfur_graphics_geometry_desc desc = {
        .positions = positions, .position_components = 3U, .vertex_count = count, .normals = normals,
        .indices = analytic ? mesh->indices : generated.indices, .index_count = mesh->index_count,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    status = sulfur_graphics_geometry_create(graphics, &desc, geometry);
    sulfur_surface_normals_destroy(&generated);
    return status;
}

static sulfur_status upload_vectors(sulfur_graphics_context *graphics, const demo_mesh *mesh,
                                    sulfur_graphics_geometry **geometry)
{
    float positions[6U * 6U];
    for (uint32_t face = 0U; face < 6U; ++face) {
        uint32_t start = face * 6U;
        sulfur_vec3f corners[3];
        sulfur_vec3f center = {0};
        for (uint32_t i = 0U; i < 6U; ++i) {
            sulfur_vec3f point = mesh->positions[mesh->indices[start + i]];
            center = sulfur_vec3f_add(center, point);
            if (i < 3U) {
                corners[i] = point;
            }
        }
        center = sulfur_vec3f_scale(center, 1.0f / 6.0f);
        sulfur_vec3f normal;
        sulfur_status status = sulfur_face_normal_f32(corners, 3U, &normal);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        pack(positions + start, sulfur_vec3f_add(center, sulfur_vec3f_scale(normal, .015f)));
        pack(positions + start + 3U, sulfur_vec3f_add(center, sulfur_vec3f_scale(normal, .39f)));
    }
    const sulfur_graphics_geometry_desc desc = {
        .positions = positions, .position_components = 3U, .vertex_count = 12U,
        .topology = SULFUR_GRAPHICS_LINES,
    };
    return sulfur_graphics_geometry_create(graphics, &desc, geometry);
}

static sulfur_status prepare(sulfur_graphics_context *graphics, panel panels[PANEL_COUNT])
{
    demo_mesh box = {0}, ball = {0}, bevel = {0};
    cube(&box);
    sphere(&ball);
    drum(&bevel);
    const double maximum = SULFUR_MATH_PI_F64;
    const double crease[] = {0.0, 42.0 * maximum / 180.0, 110.0 * maximum / 180.0};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < PANEL_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        const demo_mesh *mesh = i == 0U || i == 8U ? &box : i >= 3U && i <= 5U ? &bevel : &ball;
        bool smooth = i == 1U || i == 7U || mesh == &bevel;
        status = upload_surface(graphics, mesh, i == 6U, smooth,
            mesh == &bevel ? crease[i - 3U] : maximum, &panels[i].surface);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = upload_vectors(graphics, &box, &panels[8].vectors);
    }
    return status;
}

static sulfur_status resize(sulfur_window *window, const sulfur_window_info *info, panel panels[PANEL_COUNT])
{
    const uint32_t padding = 20U, gutter = 12U, top = 83U;
    uint32_t width = (info->logical_width - 2U * padding - 2U * gutter) / 3U;
    uint32_t height = (info->logical_height - top - padding - 2U * gutter) / 3U;
    for (size_t i = 0U; i < PANEL_COUNT; ++i) {
        sulfur_window_rect bounds = {
            (int32_t)(padding + (i % 3U) * (width + gutter)),
            (int32_t)(top + (i / 3U) * (height + gutter)),
            width, height,
        };
        sulfur_status status;
        if (panels[i].pane == NULL) {
            const sulfur_pane_config config = {
                .bounds = bounds, .stacking_order = (int32_t)i + 1,
                .visible = true, .buffered = i == 8U,
            };
            status = sulfur_pane_create(window, &config, &panels[i].pane);
        } else {
            status = sulfur_pane_set_bounds(panels[i].pane, &bounds);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        panels[i].bounds = bounds;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status draw_card(panel *panel, size_t index, float angle)
{
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_pane_frame_begin(panel->pane, &target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    float width = (float)panel->bounds.width;
    float height = (float)panel->bounds.height;
    status = sulfur_graphics_clear(target, card);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, 0.0f, width, 0.0f, height);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, panel->title, 14.0f, 25.0f, 17.0f, width - 28.0f, ink);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, panel->description, 14.0f, height - 12.0f, 13.0f,
                                           width - 28.0f, muted);
    }
    sulfur_mat4f projection;
    const sulfur_mat4f model = sulfur_transform_compose_f32(
        sulfur_transform_rotate_y_f32(angle * .63f + .55f),
        sulfur_transform_compose_f32(sulfur_transform_rotate_x_f32(.29f),
            index == 7U ? sulfur_transform_scale_f32(
                (sulfur_vec3f){1.26f + .12f * sinf(angle), .62f, .93f}) : sulfur_mat4f_identity()));
    const sulfur_mat4f view = sulfur_transform_translation_f32((sulfur_vec3f){0, -.11f, -4.45f});
    const sulfur_graphics_depth_state depth = {.test = true, .write = true};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_perspective_f32(.65f, width / height, .1f, 20.0f, &projection);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_spatial_normals(target, panel->surface, model, view, projection, depth);
    }
    if (status == SULFUR_STATUS_SUCCESS && panel->vectors != NULL) {
        status = sulfur_graphics_draw_spatial(target, panel->vectors,
            (sulfur_graphics_color){1, .94f, .54f, 1}, model, view, projection,
            (sulfur_graphics_depth_state){.test = true});
    }
    sulfur_status end = sulfur_pane_frame_end(panel->pane);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

static sulfur_status draw_header(sulfur_pane *pane, const sulfur_window_info *info)
{
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_pane_frame_begin(pane, &target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    float width = (float)info->logical_width;
    status = sulfur_graphics_clear(target, base);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, 0.0f, width, 0.0f, (float)info->logical_height);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, "Surface normals", 20, 36, 27, width - 40, ink);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, "World-space directions mapped to color", 20, 61, 14, width - 40, muted);
    }
    const sulfur_graphics_color colors[] = {{1, .36f, .42f, 1}, {.32f, .88f, .54f, 1}, {.41f, .68f, 1, 1}};
    const char *axes[] = {"X", "Y", "Z"};
    for (size_t i = 0U; i < 3U && status == SULFUR_STATUS_SUCCESS; ++i) {
        float x = width - 142.0f + (float)i * 42.0f;
        status = sulfur_graphics_fill_rounded_rect(target, x, 41, 12, 12, 3, colors[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw_text(target, axes[i], x + 17.0f, 52, 13, 20, ink);
        }
    }
    sulfur_status end = sulfur_pane_frame_end(pane);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

static sulfur_status draw_window(sulfur_window *window, sulfur_pane *header,
    const sulfur_window_info *info, panel panels[PANEL_COUNT], float angle)
{
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_window_frame_begin(window, &target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = draw_header(header, info);
    for (size_t i = 0U; i < PANEL_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = draw_card(&panels[i], i, angle);
    }
    sulfur_status end = sulfur_window_frame_end(window);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

static sulfur_status run(size_t limit)
{
    panel panels[PANEL_COUNT] = {
        {.title = "Flat cube", .description = "One direction per polygon face"},
        {.title = "Smooth sphere", .description = "Area-weighted vertex normals"},
        {.title = "Faceted sphere", .description = "Same mesh with flat normals"},
        {.title = "Crease: 0°", .description = "Sharp edges between faces"},
        {.title = "Crease: 42°", .description = "Smooth bevels, sharp bands"},
        {.title = "Crease: 110°", .description = "Smoothing across all shared edges"},
        {.title = "Explicit normals", .description = "Object-space radial directions"},
        {.title = "Nonuniform scale", .description = "Inverse transpose follows the model"},
        {.title = "Face normal vectors", .description = "Line geometry at face centers"},
    };
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_window_context *windows = NULL;
    sulfur_window *window = NULL;
    sulfur_pane *header = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_status status = sulfur_event_context_create(NULL, &events);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_loop_create(events, NULL, &loop);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_context_create(&windows);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_attach_event_loop(windows, loop);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_window_config config;
        sulfur_window_config_default(&config);
        config.title = "Sulfur Surface Normals";
        config.width = 1020U;
        config.height = 720U;
        config.min_width = 816U;
        config.min_height = 625U;
        status = sulfur_window_create(windows, &config, &window);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_get_default_pane(window, &header);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_context_get_graphics(windows, &graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = prepare(graphics, panels);
    }
    uint32_t width = 0U, height = 0U;
    size_t frames = 0U;
    struct timespec started;
    if (status == SULFUR_STATUS_SUCCESS && clock_gettime(CLOCK_MONOTONIC, &started) != 0) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window)) {
        sulfur_window_info info;
        status = sulfur_window_get_info(window, &info);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        if (!info.minimized) {
            if (width != info.logical_width || height != info.logical_height) {
                status = resize(window, &info, panels);
                width = info.logical_width;
                height = info.logical_height;
            }
            struct timespec time;
            if (status == SULFUR_STATUS_SUCCESS && clock_gettime(CLOCK_MONOTONIC, &time) != 0) {
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                double elapsed = (double)(time.tv_sec - started.tv_sec) +
                    (double)(time.tv_nsec - started.tv_nsec) * 1.0e-9;
                status = draw_window(window, header, &info, panels, (float)fmod(elapsed, 1000.0));
            }
            if (status == SULFUR_STATUS_SUCCESS && ++frames == limit) {
                break;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = info.minimized ? sulfur_event_loop_wait(loop)
                                    : sulfur_event_loop_wait_timeout(loop, 16666667U);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_event_loop_dispatch(loop, 0U, NULL);
        }
    }
    sulfur_window_destroy(window);
    for (size_t i = 0U; i < PANEL_COUNT; ++i) {
        sulfur_graphics_geometry *items[] = {panels[i].surface, panels[i].vectors};
        for (size_t j = 0U; j < 2U; ++j) {
            if (items[j] != NULL) {
                sulfur_status end = sulfur_graphics_geometry_destroy(items[j]);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = end;
                }
            }
        }
    }
    sulfur_window_context_destroy(windows);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    if (status == SULFUR_STATUS_SUCCESS) {
        printf("Presented %zu surface-normal frames\n", frames);
    }
    return status;
}

int main(int argc, char **argv)
{
    size_t limit = 0U;
    if (argc != 1) {
        char *end = NULL;
        errno = 0;
        unsigned long long count = argc == 3 && strcmp(argv[1], "--frames") == 0 && argv[2][0] != '-'
            ? strtoull(argv[2], &end, 10) : 0U;
        if (count == 0U || errno != 0 || end == NULL || *end != '\0' || count > SIZE_MAX) {
            fputs("Usage: normals [--frames N]\n", stderr);
            return 2;
        }
        limit = (size_t)count;
    }
    sulfur_status status = run(limit);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Surface Normals failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    return 0;
}
