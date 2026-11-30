#define _POSIX_C_SOURCE 200809L
#include <sulfur/math.h>
#include <sulfur/graphics_scene.h>
#include <sulfur/input.h>
#include <sulfur/scene.h>
#include <sulfur/window.h>

#include <errno.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { WIDTH = 870, HEIGHT = 650, MIXED = 0, PLANETARY = 1, CUSTOM = 2, OBJECTS = 4 };
static const char *const coordinate_names[] = {"Cartesian", "Spherical", "Cylindrical", "Custom shear"};
static const char *const planet_names[] = {"Planet-centered", "Satellite (N-body)", "City (geodetic)", "Object (local frame)"};

struct demonstration {
    sulfur_scene *scene;
    sulfur_scene_instance *instance;
    sulfur_graphics_scene_renderer *renderer;
    sulfur_primitive_mesh *primitives[OBJECTS];
    sulfur_mesh_section sections[OBJECTS];
    sulfur_mesh_material materials[OBJECTS];
    sulfur_coordinate_custom mapping;
    sulfur_coordinate_system custom, sphere, cylinder, geodetic;
    sulfur_reference_frame planet, surface, city;
    double curvature;
    sulfur_vec3d orbit[2], velocity[2];
    uint32_t selected, axis;
    double change;
    uint64_t window_id;
};

static sulfur_status shear(const double *input, double *output, void *user)
{
    output[0] = input[0]; output[1] = input[1] + *(double *)user * input[0] * input[0]; output[2] = input[2];
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status unshear(const double *input, double *output, void *user)
{
    output[0] = input[0]; output[1] = input[1] - *(double *)user * input[0] * input[0]; output[2] = input[2];
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status shear_jacobian(const double *input, double *output, void *user)
{
    const sulfur_mat3d m = {{1, 0, 0, 2 * *(double *)user * input[0], 1, 0, 0, 0, 1}};
    memcpy(output, m.m, sizeof(m.m));
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status shear_inverse_jacobian(const double *input, double *output, void *user)
{
    double reversed = -*(double *)user;
    return shear_jacobian(input, output, &reversed);
}

static sulfur_status rotate_planet(double time, sulfur_mat4d *offset, void *user)
{
    (void)user;
    *offset = sulfur_transform_rotate_z_f64(time * .2);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_event_flow key(const void *payload, void *user)
{
    const sulfur_input_event *event = payload;
    struct demonstration *demo = user;
    if (event->window_id == demo->window_id && (event->kind == SULFUR_INPUT_KEY_PRESSED ||
                                               event->kind == SULFUR_INPUT_KEY_REPEATED)) {
        switch (event->control_index) {
            case KEY_TAB: demo->selected = (demo->selected + 1U) % OBJECTS; break;
            case KEY_UP: demo->axis = (demo->axis + 1U) % 3U; break;
            case KEY_DOWN: demo->axis = (demo->axis + 2U) % 3U; break;
            case KEY_LEFT: demo->change -= .08; break;
            case KEY_RIGHT: demo->change += .08; break;
            default: break;
        }
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status add_mesh(struct demonstration *demo, unsigned object, uint32_t *mesh_id)
{
    sulfur_primitive_mesh *primitive = NULL;
    const sulfur_primitive_plane_desc patch = {.width = 2.4f, .height = 2.4f, .x_segments = 28U, .y_segments = 28U,
        .normal = {0, 1, 0}, .up = {0, 0, -1}};
    const bool warp = COORDINATE_EXAMPLE == CUSTOM && object == 3U;
    sulfur_status status = warp ? sulfur_primitive_plane(&patch, NULL, &primitive) :
        sulfur_primitive_sphere(.65f, 36U, 18U, NULL, &primitive);
    sulfur_scene_mesh scene_mesh = {0};
    if (status == SULFUR_STATUS_SUCCESS && warp) {
        const uint32_t count = primitive->geometry.vertex_count;
        sulfur_vec3d *native = calloc(count, sizeof(*native));
        if (native == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        } else {
            for (uint32_t i = 0U; i < count; ++i) {
                const sulfur_vec3f p = primitive->positions[i];
                native[i] = (sulfur_vec3d){p.x, p.y, p.z};
            }
            const sulfur_geometry_coordinate_map map = {.coordinates = &demo->custom, .positions = native,
                .vertex_count = count, .normals = primitive->normals, .triangles = primitive->indices,
                .index_count = primitive->geometry.index_count};
            status = sulfur_geometry_map_coordinates(&map, primitive->vertices, primitive->indices, &primitive->geometry.bounds);
            free(native);
        }
    }
    sulfur_mesh_section *section = &demo->sections[object];
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_mesh_asset_from_primitive(primitive, section, 1U, &scene_mesh.geometry);
    }
    const sulfur_vec3f colors[] = {{.25f, .69f, 1.f}, {1.f, .58f, .24f}, {.37f, .88f, .58f}, {.85f, .43f, .94f}};
    const sulfur_mesh_map absent = sulfur_mesh_map_default();
    demo->materials[object] = (sulfur_mesh_material){.diffuse = colors[object], .ambient = {.35f, .35f, .35f}, .opacity = 1.f,
        .shading = SULFUR_MESH_SHADING_DIFFUSE, .diffuse_map = absent, .opacity_map = absent, .bump_map = absent};
    if (status == SULFUR_STATUS_SUCCESS) {
        section->material = 0U;
        scene_mesh.geometry.materials = &demo->materials[object];
        scene_mesh.geometry.material_count = 1U;
    }
    demo->primitives[object] = primitive;
    if (status == SULFUR_STATUS_SUCCESS) {
        scene_mesh.name = "Generated mesh";
        status = sulfur_scene_add_mesh(demo->scene, &scene_mesh, mesh_id);
    }
    return status;
}

static sulfur_status prepare(struct demonstration *demo, sulfur_graphics_context *graphics)
{
    demo->curvature = .55;
    demo->mapping = (sulfur_coordinate_custom){.dimensions = 3U, .embedding_dimensions = 3U,
        .forward = shear, .inverse = unshear, .jacobian = shear_jacobian, .inverse_jacobian = shear_inverse_jacobian,
        .user = &demo->curvature, .thread_safe = true};
    demo->custom = (sulfur_coordinate_system){.kind = SULFUR_COORDINATE_CUSTOM, .custom = &demo->mapping};
    demo->sphere.kind = SULFUR_COORDINATE_SPHERICAL;
    demo->cylinder.kind = SULFUR_COORDINATE_CYLINDRICAL;
    demo->geodetic = (sulfur_coordinate_system){.kind = SULFUR_COORDINATE_GEODETIC, .equatorial_radius = 3, .polar_radius = 2.7};
    const sulfur_quatd identity = {0, 0, 0, 1};
    demo->planet = (sulfur_reference_frame){.origin = {1e14, -2e14, 3e14}, .orientation = identity, .units = 1};
    demo->surface = (sulfur_reference_frame){.parent = &demo->planet, .coordinates = &demo->geodetic,
        .orientation = identity, .units = 1, .motion = rotate_planet};
    demo->city = (sulfur_reference_frame){.parent = &demo->surface, .origin = {1.1, .7, .2}, .orientation = identity, .units = 1};
    if (COORDINATE_EXAMPLE == MIXED) {
        demo->planet = (sulfur_reference_frame){.origin = {.16, -.3, 0}, .orientation = identity, .units = 1};
        demo->surface = (sulfur_reference_frame){.parent = &demo->planet, .coordinates = &demo->cylinder,
            .origin = {-.2, 0, 0}, .orientation = identity, .units = 1};
    }
    demo->orbit[1] = (sulfur_vec3d){5.5, 0, 0};
    demo->velocity[1] = (sulfur_vec3d){0, 2.2, 0};
    const sulfur_scene_placement ordinary[] = {
        {true, {-3.6, .45, 0}, NULL, NULL, 0},
        {true, {1.45, SULFUR_MATH_PI_F64 / 2, 2.3}, &demo->sphere, COORDINATE_EXAMPLE == MIXED ? &demo->planet : NULL, 0},
        {true, {1.55, .42, 0}, &demo->cylinder, COORDINATE_EXAMPLE == MIXED ? &demo->surface : NULL, 0},
        {true, {3.55, -.55 * 3.55 * 3.55 - .5, 0}, &demo->custom, NULL, 0},
    };
    const sulfur_scene_placement orbital[] = {
        {true, {0, 0, 0}, NULL, &demo->planet, 0},
        {true, {5.5, 0, 0}, NULL, &demo->planet, 0},
        {true, {1.1, .7, .2}, NULL, &demo->surface, 0},
        {true, {1.35, .1, .7}, NULL, &demo->city, 0},
    };
    sulfur_status status = sulfur_scene_create(NULL, &demo->scene);
    if (COORDINATE_EXAMPLE == MIXED) {
        sulfur_scene_node shared = sulfur_scene_node_default();
        shared.name = "Survey marker";
        uint32_t definition, occurrences[OBJECTS];
        if (status == SULFUR_STATUS_SUCCESS) status = add_mesh(demo, 0U, &shared.mesh);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_add_definition(demo->scene, &shared, &definition);
        for (uint32_t i = 0U; i < OBJECTS && status == SULFUR_STATUS_SUCCESS; ++i) {
            status = sulfur_scene_instantiate(demo->scene, definition, UINT32_MAX, &occurrences[i]);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_instance_create(sulfur_scene_get_asset(demo->scene), &demo->instance);
        }
        for (uint32_t i = 0U; i < OBJECTS && status == SULFUR_STATUS_SUCCESS; ++i) {
            status = sulfur_scene_instance_set_placement(demo->instance, occurrences[i], &ordinary[i]);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            puts("One marker definition and mesh, four independent positions in three reference frames.");
        }
        return status == SULFUR_STATUS_SUCCESS ?
            sulfur_graphics_scene_renderer_create(graphics,demo->instance,&demo->renderer) : status;
    }
    for (unsigned i = 0U; i < OBJECTS && status == SULFUR_STATUS_SUCCESS; ++i) {
        const bool planetary = COORDINATE_EXAMPLE == PLANETARY;
        sulfur_scene_node node = sulfur_scene_node_default();
        node.name = planetary ? planet_names[i] : coordinate_names[i];
        node.placement = planetary ? orbital[i] : ordinary[i];
        if (planetary) {
            const float scale = i == 0U ? 3.f / .65f : i == 1U ? .62f : .38f;
            node.local = sulfur_transform_scale_f32((sulfur_vec3f){scale, scale, i == 0U ? 2.7f / .65f : scale});
        } else if (COORDINATE_EXAMPLE == CUSTOM && i == 3U) {
            node.local = sulfur_transform_rotate_x_f32(.65f);
            const sulfur_vec3d position = node.placement.position;
            const double native[] = {position.x, position.y, position.z};
            double mapped[3], recovered[3];
            status = sulfur_coordinate_convert_f64(&demo->custom, NULL, native, mapped);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_coordinate_convert_f64(NULL, &demo->custom, mapped, recovered);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                printf("Custom placement forward (%g, %g, %g), inverse (%g, %g, %g)\n",
                    mapped[0], mapped[1], mapped[2], recovered[0], recovered[1], recovered[2]);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = add_mesh(demo, i, &node.mesh);
        }
        uint32_t id;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_add_node(demo->scene, &node, &id);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_create(sulfur_scene_get_asset(demo->scene),&demo->instance);
    }
    return status == SULFUR_STATUS_SUCCESS ?
        sulfur_graphics_scene_renderer_create(graphics,demo->instance,&demo->renderer) : status;
}

static sulfur_status evaluate(struct demonstration *demo, double time)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (COORDINATE_EXAMPLE == PLANETARY) {
        const double masses[] = {26.5, .01};
        status = sulfur_nbody_step_f64(NULL, 2U, demo->orbit, demo->velocity, masses, 1.0, .001, .016, 1U);
        sulfur_scene_placement satellite;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_instance_get_placement(demo->instance, 1U, &satellite);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            satellite.position = demo->orbit[1];
            status = sulfur_scene_instance_set_placement(demo->instance, 1U, &satellite);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && demo->change != 0.0) {
        sulfur_scene_placement placement;
        status = sulfur_scene_instance_get_placement(demo->instance, demo->selected, &placement);
        if (status == SULFUR_STATUS_SUCCESS) {
            double values[] = {placement.position.x, placement.position.y, placement.position.z};
            values[demo->axis] += demo->change;
            if (placement.coordinates == &demo->sphere) {
                values[0] = fmax(.05, values[0]);
                values[1] = fmax(0, fmin(SULFUR_MATH_PI_F64, values[1]));
            } else if (placement.coordinates == &demo->cylinder) {
                values[0] = fmax(.05, values[0]);
            } else if (placement.frame == &demo->surface) {
                values[0] = fmax(-1.55, fmin(1.55, values[0]));
                values[2] = fmax(-1, values[2]);
            }
            placement.position = (sulfur_vec3d){values[0], values[1], values[2]};
            status = sulfur_scene_instance_set_placement(demo->instance, demo->selected, &placement);
            if (placement.frame == &demo->surface && status == SULFUR_STATUS_SUCCESS) {
                demo->city.origin = placement.position;
                ++demo->city.revision;
            }
        }
        demo->change = 0.0;
    }
    return status == SULFUR_STATUS_SUCCESS ? sulfur_scene_instance_update_at(demo->instance, time) : status;
}

static sulfur_status draw(struct demonstration *demo, sulfur_graphics_target *target, uint32_t width, uint32_t height)
{
    sulfur_status status = sulfur_graphics_clear(target, (sulfur_graphics_color){.043f, .061f, .094f, 1});
    const sulfur_graphics_light lights[] = {
        {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .intensity = 1.15f, .direction = {-.4f, -.7f, -1},
            .color = {1, .96f, .89f}, .enabled = true},
        {.type = SULFUR_GRAPHICS_LIGHT_AMBIENT, .intensity = .35f, .color = {.7f, .78f, 1}, .enabled = true},
    };
    sulfur_mat4f projection;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_orthographic_f32(-6, 6, -4.5f, 4.5f, .1f, 40, &projection);
    }
    const sulfur_vec3d origin = COORDINATE_EXAMPLE == PLANETARY ? demo->planet.origin : (sulfur_vec3d){0};
    const sulfur_mat4f view = sulfur_transform_compose_f32(sulfur_transform_translation_f32((sulfur_vec3f){0, .55f, -15}),
        sulfur_transform_rotate_x_f32(COORDINATE_EXAMPLE == PLANETARY ? .32f : .1f));
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_scene_renderer_prepare(demo->renderer,SULFUR_DEFORMATION_AUTO);
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_graphics_scene_draw command = {.camera={.view=view,.projection=projection,.origin=origin},
            .depth={.test=true,.write=true},.additional_lights=lights,.additional_light_count=2U};
        status = sulfur_graphics_scene_renderer_draw(demo->renderer,target,&command);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, 0, (float)width, 0, (float)height);
    }
    const sulfur_graphics_color ink = {.88f, .93f, 1, 1}, accent = {.95f, .75f, .43f, 1};
    const char *title = COORDINATE_EXAMPLE == PLANETARY ? "Planetary reference frames" :
        COORDINATE_EXAMPLE == CUSTOM ? "Application-defined coordinates" : "One definition, four coordinate placements";
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, title, 26, 35, 24, (float)width - 52, ink);
    }
    for (uint32_t i = 0U; i < OBJECTS && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_scene_placement placement;
        sulfur_mat4d world;
        status = sulfur_scene_instance_get_placement(demo->instance, i, &placement);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_instance_get_world_f64(demo->instance, i, &world, NULL);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            char label[170];
            const char *name = (COORDINATE_EXAMPLE == PLANETARY ? planet_names : coordinate_names)[i];
            snprintf(label, sizeof(label), "%s  (%.3f, %.3f, %.3f)   →   (%.3f, %.3f, %.3f)%s", name,
                placement.position.x, placement.position.y, placement.position.z,
                world.m[3] - origin.x, world.m[7] - origin.y, world.m[11] - origin.z,
                COORDINATE_EXAMPLE == PLANETARY ? " relative" : "");
            status = sulfur_graphics_draw_text(target, label, 27, (float)height - 122 + 21.f * i, 15,
                (float)width - 54, i == demo->selected ? accent : ink);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        char edit[110];
        snprintf(edit, sizeof(edit), "Tab selects an object   ↑ ↓ select component %u   ← → change its native value", demo->axis + 1U);
        status = sulfur_graphics_draw_text(target, edit, 27, (float)height - 24, 14, (float)width - 54, ink);
    }
    return status;
}

int main(int argc, char **argv)
{
    bool headless = false;
    unsigned long limit = 0U;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--headless") == 0) {
            headless = true;
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc && argv[i + 1][0] >= '1' && argv[i + 1][0] <= '9') {
            char *end;
            errno = 0;
            limit = strtoul(argv[++i], &end, 10);
            if (errno != 0 || *end != '\0') {
                return 2;
            }
        } else {
            return 2;
        }
    }
    if (headless && limit == 0U) {
        limit = 1U;
    }
    struct demonstration demo = {0};
    sulfur_window_context *windows = NULL;
    sulfur_window *window = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *offscreen = NULL;
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    sulfur_event_subscription subscription;
    sulfur_status status;
    if (headless) {
        status = sulfur_graphics_context_create(&graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_offscreen_target_create(graphics, WIDTH, HEIGHT, &offscreen);
        }
    } else {
        status = sulfur_window_context_create(&windows);
        sulfur_window_config config;
        sulfur_window_config_default(&config);
        config.title = "Sulfur Coordinate Scenes";
        config.width = WIDTH;
        config.height = HEIGHT;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_create(windows, &config, &window);
        }
        sulfur_window_info info;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_get_info(window, &info);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            demo.window_id = info.id;
            status = sulfur_window_context_get_graphics(windows, &graphics);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_event_context_create(NULL, &events);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_event_loop_create(events, NULL, &loop);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_attach_event_loop(windows, loop);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_input_context_create(&input);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_event_on(events, &sulfur_input_event_type, 0, key, &demo, &subscription);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_attach_input(windows, input);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = prepare(&demo, graphics);
    }
    unsigned long frame = 0U;
    const struct timespec delay = {.tv_nsec = 16666667L};
    while (status == SULFUR_STATUS_SUCCESS && (limit == 0U || frame < limit) &&
           (headless || !sulfur_window_should_close(window))) {
        sulfur_window_info info = {.logical_width = WIDTH, .logical_height = HEIGHT};
        sulfur_graphics_target *target = offscreen;
        if (!headless) {
            status = sulfur_event_loop_poll(loop);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_event_loop_dispatch(loop, 0U, NULL);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_window_get_info(window, &info);
            }
            if (sulfur_window_should_close(window)) {
                break;
            }
            if (status == SULFUR_STATUS_SUCCESS && info.minimized) {
                nanosleep(&delay, NULL);
                continue;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = evaluate(&demo, .016 * frame);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = headless ? sulfur_graphics_begin(target, WIDTH, HEIGHT, 1U) : sulfur_window_frame_begin(window, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = draw(&demo, target, info.logical_width, info.logical_height);
            const sulfur_status end = headless ? sulfur_graphics_end(target) : sulfur_window_frame_end(window);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
        ++frame;
        if (!headless) {
            nanosleep(&delay, NULL);
        }
    }
    if (headless && status == SULFUR_STATUS_SUCCESS && COORDINATE_EXAMPLE == MIXED) {
        uint8_t *pixels = malloc(WIDTH * HEIGHT * 4U);
        status = pixels != NULL ? sulfur_graphics_target_read_rgba8(offscreen, pixels, WIDTH * HEIGHT * 4U) :
            SULFUR_STATUS_ALLOCATION_FAILED;
        if (status == SULFUR_STATUS_SUCCESS) {
            size_t colored = 0U;
            for (size_t i = WIDTH * 110U * 4U; i < WIDTH * 480U * 4U; i += 4U) {
                colored += memcmp(pixels, pixels + i, 3U) != 0;
            }
            if (colored < 400U) {
                status = SULFUR_STATUS_COMPUTE_FAILED;
            } else {
                printf("Verified %zu non-background pixels in the marker region\n", colored);
            }
        }
        free(pixels);
    }
    sulfur_graphics_target_destroy(offscreen);
    sulfur_window_destroy(window);
    if (demo.renderer != NULL) {
        const sulfur_status released = sulfur_graphics_scene_renderer_destroy(demo.renderer);
        if (status == SULFUR_STATUS_SUCCESS) status = released;
    }
    sulfur_scene_instance_destroy(demo.instance);
    sulfur_scene_destroy(demo.scene);
    for (unsigned i = 0U; i < OBJECTS; ++i) {
        sulfur_primitive_mesh_destroy(demo.primitives[i]);
    }
    sulfur_window_context_destroy(windows);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    sulfur_input_context_destroy(input);
    if (headless && graphics != NULL) {
        const sulfur_status released = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = released;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Coordinate scene failed (%s)\n", sulfur_status_string(status));
        return 1;
    }
    printf("Rendered %lu frames %s\n", frame, headless ? "offscreen" : "on Wayland");
    return 0;
}
