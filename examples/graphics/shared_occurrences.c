#define _POSIX_C_SOURCE 200809L
#include "examples/graphics/showcase.h"

#include "tests/integration/visual_example.h"

#include <sulfur/graphics_scene.h>
#include <sulfur/input.h>
#include <sulfur/window.h>

#include "input/input_codes.h"
#include <stdio.h>
#include <time.h>

enum { FOREST, BUILDINGS, ANIMATION };
enum { WIDTH = 960, HEIGHT = 640, MAX_PLACEMENTS = 64, MAX_MESHES = 4 };

struct mesh_resource {
    sulfur_primitive_mesh *primitive;
    sulfur_mesh_section sections[6];
    sulfur_mesh_material material;
    sulfur_scene_morph morph;
    sulfur_morph_shape shape;
    sulfur_vec3f *delta;
};

struct demo {
    unsigned mode;
    sulfur_scene *scene;
    sulfur_scene_instance *instances[2];
    struct mesh_resource resources[MAX_MESHES];
    sulfur_graphics_scene_renderer *renderers[2];
    uint32_t camera;
    uint32_t mesh_count, shared_definition, ceiling, count, selected;
    uint32_t placements[MAX_PLACEMENTS], objects[MAX_PLACEMENTS];
    sulfur_mat4f original;
    bool moved[MAX_PLACEMENTS];
    bool changed, shared, reset, capture, restore;
    sulfur_animation_playback playback;
    sulfur_scene_state *saved;
    struct {
        uint32_t count, selected;
        bool moved[MAX_PLACEMENTS], shared;
    } saved_controls;
};

static sulfur_mat4f placement(float x, float y, float z, float sx, float sy, float sz)
{
    return sulfur_mat4f_multiply(sulfur_transform_translation_f32((sulfur_vec3f){x,y,z}),
        sulfur_transform_scale_f32((sulfur_vec3f){sx,sy,sz}));
}

static sulfur_status child(struct demo *demo, uint32_t parent, uint32_t definition)
{
    uint32_t edge;
    return sulfur_scene_add_definition_child(demo->scene, parent, definition, &edge);
}

static sulfur_status shape(struct demo *demo, unsigned primitive,
    sulfur_vec3f color, const char *name, sulfur_mat4f local, uint32_t *definition)
{
    struct mesh_resource *resource = &demo->resources[demo->mesh_count++];
    const sulfur_primitive_box_description box = {1,1,1,1U,1U,1U,SULFUR_BOX_ALL_FACES};
    sulfur_status status;
    if (primitive == 0U) {
        status = sulfur_primitive_box(&box, NULL, &resource->primitive);
    } else if (primitive == 1U) {
        status = sulfur_primitive_cylinder(.5f, 1, 16U, 1U, SULFUR_REVOLVED_ALL_SURFACES, NULL, &resource->primitive);
    } else {
        status = sulfur_primitive_cone(.5f, 1, 20U, 1U, SULFUR_REVOLVED_ALL_SURFACES, NULL, &resource->primitive);
    }
    sulfur_scene_mesh source = {.name = name};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_mesh_asset_from_primitive(resource->primitive, resource->sections, 6U, &source.geometry);
    }
    const bool morph = demo->mode == ANIMATION && demo->mesh_count == 1U;
    resource->material = sulfur_mesh_material_default(morph ? SULFUR_SHADING_PBR : SULFUR_SHADING_TRADITIONAL);
    resource->material.diffuse = color;
    resource->material.ambient = (sulfur_vec3f){.4f,.4f,.4f};
    resource->material.pbr.roughness = .42f;
    resource->material.pbr.metallic = .16f;
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t i = 0U; i < source.geometry.section_count; ++i) {
            resource->sections[i].material = 0U;
        }
        source.geometry.materials = &resource->material;
        source.geometry.material_count = 1U;
        if (morph) {
            const uint32_t vertices = source.geometry.vertex_count;
            resource->delta = calloc(vertices, sizeof(*resource->delta));
            if (resource->delta == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            for (uint32_t i = 0U; i < vertices; ++i) {
                const sulfur_vec3f p = source.geometry.positions[i];
                resource->delta[i] = (sulfur_vec3f){.35f * p.x, 1.2f * p.y, .35f * p.z};
            }
            resource->shape = (sulfur_morph_shape){.name = "Stretch", .weight = 1.f, .positions = resource->delta};
            resource->morph = (sulfur_scene_morph){.name = "Stretch", .shapes = &resource->shape,
                .shape_count = 1U, .max_weight = 1.f};
            source.morphs = &resource->morph;
            source.morph_count = 1U;
        }
    }
    uint32_t mesh_id;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_add_mesh(demo->scene, &source, &mesh_id);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_scene_node node = sulfur_scene_node_default();
        node.name = name;
        node.mesh = mesh_id;
        node.local = local;
        status = sulfur_scene_add_definition(demo->scene, &node, definition);
    }
    return status;
}

static sulfur_status prepare(struct demo *demo, sulfur_graphics_context *graphics)
{
    sulfur_status status = sulfur_scene_create(NULL, &demo->scene);
    sulfur_scene_node group = sulfur_scene_node_default();
    uint32_t assembly, part = UINT32_MAX;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_add_definition(demo->scene, &group, &assembly);
    }
    if (demo->mode == FOREST) {
        demo->ceiling = MAX_PLACEMENTS;
        demo->count = 36U;
        demo->original = placement(0, 1.75f, 0, 1.55f, 1.75f, 1.55f);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = shape(demo, 1U, (sulfur_vec3f){.47f,.25f,.12f}, "Trunk",
                placement(0,.58f,0,.36f,1.3f,.36f), &part);
        }
        if (status == SULFUR_STATUS_SUCCESS) status = child(demo, assembly, part);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = shape(demo, 2U, (sulfur_vec3f){.23f,.68f,.38f}, "Crown", demo->original,
                &demo->shared_definition);
        }
    } else if (demo->mode == BUILDINGS) {
        demo->ceiling = demo->count = 4U;
        demo->original = placement(0,0,0,.6f,.64f,.12f);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = shape(demo, 0U, (sulfur_vec3f){.61f,.42f,.31f}, "Building shell",
                placement(0,1.22f,0,2.8f,2.45f,1.35f), &part);
        }
        if (status == SULFUR_STATUS_SUCCESS) status = child(demo, assembly, part);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = shape(demo, 0U, (sulfur_vec3f){.72f,.30f,.24f}, "Door",
                placement(0,.52f,.70f,.54f,1.04f,.13f), &part);
        }
        if (status == SULFUR_STATUS_SUCCESS) status = child(demo, assembly, part);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = shape(demo, 0U, (sulfur_vec3f){.45f,.80f,1}, "Window",
                demo->original, &demo->shared_definition);
        }
    } else {
        demo->ceiling = demo->count = 2U;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = shape(demo, 0U, (sulfur_vec3f){.34f,.72f,1}, "Animated mesh",
                sulfur_mat4f_identity(), &demo->shared_definition);
        }
    }
    if (demo->mode == BUILDINGS) {
        for (unsigned i = 0U; i < 4U && status == SULFUR_STATUS_SUCCESS; ++i) {
            group.local = placement(i % 2U == 0U ? -.88f : .88f, i < 2U ? .83f : 1.78f, .71f, 1,1,1);
            status = sulfur_scene_add_definition(demo->scene, &group, &part);
            if (status == SULFUR_STATUS_SUCCESS) status = child(demo, part, demo->shared_definition);
            if (status == SULFUR_STATUS_SUCCESS) status = child(demo, assembly, part);
        }
    } else if (status == SULFUR_STATUS_SUCCESS) {
        status = child(demo, assembly, demo->shared_definition);
    }
    for (uint32_t i = 0U; i < demo->ceiling && status == SULFUR_STATUS_SUCCESS; ++i) {
        group.local = sulfur_mat4f_identity();
        if (demo->mode == FOREST) {
            const float scale = .75f + .11f * (float)(i % 5U);
            group.local = sulfur_mat4f_multiply(placement(2.25f * ((float)(i % 8U) - 3.5f), 0,
                -2.2f * (float)(i / 8U), scale, scale, scale), sulfur_transform_rotate_y_f32((float)i * .34f));
            group.visible = i < demo->count;
        } else if (demo->mode == BUILDINGS) {
            group.local = placement(3.45f * ((float)i - 1.5f),0,0,1,1,1);
        } else {
            group.local = placement(2.15f * ((float)i - .5f), 0, 0, 1.3f,1.3f,1.3f);
        }
        status = sulfur_scene_add_node(demo->scene, &group, &demo->placements[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_instantiate(demo->scene, assembly, demo->placements[i], &demo->objects[i]);
        }
    }
    sulfur_scene_light direct = sulfur_scene_light_default(SULFUR_LIGHT_DIRECTIONAL);
    direct.direction = (sulfur_vec3f){-.35f,-1,-.5f};
    direct.color = (sulfur_vec3f){1,.88f,.71f};
    direct.shadow.requested = demo->mode == ANIMATION;
    direct.shadow.resolution = 512U;
    direct.shadow.distance = 24.f;
    direct.shadow.depth_bias = .0008f;
    direct.shadow.normal_bias = .014f;
    direct.shadow.update = SULFUR_SHADOW_WHEN_INVALIDATED;
    sulfur_scene_light ambient = sulfur_scene_light_default(SULFUR_LIGHT_AMBIENT);
    ambient.color = (sulfur_vec3f){.84f,.92f,1};
    ambient.intensity = .6f;
    uint32_t id;
    sulfur_scene_node light_node = sulfur_scene_node_default();
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_add_light(demo->scene,&direct,&light_node.light);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_add_node(demo->scene,&light_node,&id);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_add_light(demo->scene,&ambient,&light_node.light);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_add_node(demo->scene,&light_node,&id);
    if (status == SULFUR_STATUS_SUCCESS && demo->mode == ANIMATION) {
        uint32_t ground;
        status = shape(demo,0U,(sulfur_vec3f){.58f,.54f,.5f},"Shadow receiver",
            placement(0,-.84f,0,6.8f,.12f,4.1f),&ground);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instantiate(demo->scene,ground,UINT32_MAX,&id);
        const sulfur_scene_camera camera = {.vertical_fov=.67f,.near_plane=.1f,.far_plane=100.f,
            .forward={0,0,-1},.up={0,1,0}};
        sulfur_scene_node node = sulfur_scene_node_default();
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_add_camera(demo->scene,&camera,&node.camera);
        const sulfur_mat4f view = sulfur_mat4f_multiply(placement(0,-.6f,-16.f,1,1,1),sulfur_transform_rotate_x_f32(.28f));
        sulfur_mat4f inverse;
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_transform_inverse_f32(view,&inverse);
        if (status == SULFUR_STATUS_SUCCESS) {
            node.local = sulfur_mat4f_multiply(placement(3.5f,0,0,1,1,1),inverse);
            status = sulfur_scene_add_node(demo->scene,&node,&demo->camera);
        }
    }
    const sulfur_scene_asset *asset = sulfur_scene_get_asset(demo->scene);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_create(asset, &demo->instances[0]);
    if (status == SULFUR_STATUS_SUCCESS && demo->mode == ANIMATION) {
        status = sulfur_scene_instance_create(asset, &demo->instances[1]);
        for (unsigned i = 0U; i < 2U && status == SULFUR_STATUS_SUCCESS; ++i) {
            status = sulfur_scene_instance_set_root(demo->instances[i], placement(i == 0U ? -3.5f : 3.5f,0,0,1,1,1));
        }
        for (unsigned j = 0U; j < 2U; ++j) {
            demo->objects[j] = sulfur_scene_next_child(asset, demo->objects[j], UINT32_MAX);
        }
        demo->playback = (sulfur_animation_playback){.speed = 1.0, .loop = true};
    }
    const unsigned count = demo->mode == ANIMATION ? 2U : 1U;
    for (unsigned i = 0U; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_scene_instance_update(demo->instances[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_scene_renderer_create(graphics,demo->instances[i],&demo->renderers[i]);
        }
    }
    return status;
}

static sulfur_event_flow key(const void *payload, void *data)
{
    struct demo *demo = data;
    const sulfur_input_event *event = payload;
    if (event->kind != SULFUR_INPUT_KEY_PRESSED) {
        return SULFUR_EVENT_CONTINUE;
    }
    const unsigned key = event->control_index;
    if (key == KEY_R) {
        demo->reset = true;
    } else if (demo->mode == ANIMATION) {
        if (key != KEY_SPACE) return SULFUR_EVENT_CONTINUE;
        demo->playback.paused = !demo->playback.paused;
    } else {
        switch (key) {
            case KEY_S: demo->shared = !demo->shared; break;
            case KEY_I: demo->moved[demo->selected] = !demo->moved[demo->selected]; break;
            case KEY_TAB: demo->selected = (demo->selected + 1U) % demo->count; break;
            case KEY_C: demo->capture = true; break;
            case KEY_L:
                if (demo->saved == NULL) return SULFUR_EVENT_CONTINUE;
                demo->restore = true;
                break;
            case KEY_EQUAL:
                if (demo->mode != FOREST || demo->count == demo->ceiling) return SULFUR_EVENT_CONTINUE;
                ++demo->count;
                break;
            case KEY_MINUS:
                if (demo->mode != FOREST || demo->count == 1U) return SULFUR_EVENT_CONTINUE;
                --demo->count;
                demo->selected %= demo->count;
                break;
            default: return SULFUR_EVENT_CONTINUE;
        }
    }
    demo->changed = true;
    return SULFUR_EVENT_STOP;
}

static sulfur_status advance_animation(struct demo *demo, double elapsed)
{
    static const sulfur_animation_key keys[] = {{.time = 0}, {.time = 1.2, .value = {1,0,0,0}}, {.time = 2.4}};
    sulfur_animation_track track = {.target = SULFUR_ANIMATION_MORPH, .key_count = 3U, .keys = keys,
        .index = demo->shared_definition, .scope = SULFUR_ANIMATION_DEFINITION};
    sulfur_animation_clip clip = {.tracks = &track, .track_count = 1U, .end = 2.4};
    if (demo->reset) demo->playback.time = 0.;
    sulfur_status status = sulfur_animation_playback_advance(&clip, elapsed, &demo->playback);
    sulfur_animation_sample sample = {.clip = &clip, .time = demo->playback.time};
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_animation_apply(demo->instances[0], &sample, NULL, 0);
    track.scope = SULFUR_ANIMATION_OCCURRENCE;
    for (unsigned i = 0U; i < 2U && status == SULFUR_STATUS_SUCCESS; ++i) {
        track.index = demo->objects[i];
        sample.time = demo->playback.time + (double)i * .78;
        if (sample.time > clip.end) sample.time -= clip.end;
        status = sulfur_animation_apply(demo->instances[1], &sample, NULL, 0);
    }
    demo->reset = false;
    return status;
}

static sulfur_status apply_edits(struct demo *demo)
{
    if (demo->reset) {
        demo->reset = demo->shared = false;
        demo->selected = 0U;
        demo->count = demo->mode == FOREST ? 36U : demo->ceiling;
        memset(demo->moved, 0, sizeof(demo->moved));
        sulfur_scene_instance_reset(demo->instances[0]);
    }
    sulfur_scene_instance *instance = demo->instances[0];
    sulfur_mat4f shared = demo->original;
    if (demo->shared) {
        shared = sulfur_mat4f_multiply(shared, sulfur_transform_scale_f32((sulfur_vec3f){1.4f, 1.35f, 1.f}));
    }
    sulfur_status status = sulfur_scene_instance_set_definition_local(instance, demo->shared_definition, shared);
    for (uint32_t i = 0U; i < demo->ceiling && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_scene_instance_set_hidden(instance, demo->placements[i], i >= demo->count);
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_mat4f local = demo->moved[i] ? placement(0,.45f,.24f,1.22f,1.22f,1.22f) : sulfur_mat4f_identity();
            if (i == demo->selected) local = sulfur_mat4f_multiply(local, sulfur_transform_rotate_y_f32(.22f));
            status = sulfur_scene_instance_set_local(instance, demo->objects[i], local);
        }
    }
    return status == SULFUR_STATUS_SUCCESS ? sulfur_scene_instance_update(instance) : status;
}

static sulfur_status draw(struct demo *demo, sulfur_graphics_target *target, uint32_t width, uint32_t height)
{
    const bool animated = demo->mode == ANIMATION;
    const float distance = demo->mode == FOREST ? 27.f : animated ? 16.f : 23.f;
    const float center_z = demo->mode == FOREST ? 7.f : 0.f;
    const sulfur_mat4f view = sulfur_mat4f_multiply(placement(0, -.6f, -distance,1,1,1),
        sulfur_mat4f_multiply(sulfur_transform_rotate_x_f32(animated ? .28f : .48f), placement(0,0,center_z,1,1,1)));
    sulfur_graphics_scene_draw params = {.camera={.view=view,.near_plane=.1f,.far_plane=100.f},
        .shadow_atlas_size=animated ? 512U : 0U,
        .depth={.test=true,.write=true,.cull=SULFUR_GRAPHICS_CULL_BACK}};
    const float aspect = (float)width/(float)height;
    sulfur_status status = animated ? sulfur_graphics_scene_camera_prepare(demo->instances[0],demo->camera,aspect,&params.camera) :
        sulfur_transform_perspective_f32(.67f,aspect,.1f,100.f,&params.camera.projection);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_clear(target,(sulfur_graphics_color){.045f,.08f,.13f,1});
    for (unsigned branch = 0U; branch < (animated ? 2U : 1U) && status == SULFUR_STATUS_SUCCESS; ++branch) {
        status = sulfur_graphics_scene_renderer_prepare(demo->renderers[branch],SULFUR_DEFORMATION_AUTO);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_scene_renderer_draw(demo->renderers[branch],target,&params);
        }
    }
    const sulfur_graphics_color white = {.9f,.95f,1,1};
    sulfur_scene_stats stats;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_get_stats(demo->instances[0], &stats);
    if (status == SULFUR_STATUS_SUCCESS) {
        char label[240];
        int used = snprintf(label, sizeof(label), "%u definitions   %u occurrences   %u unique meshes   %u updated",
            stats.definitions, stats.occurrences, stats.mesh_resources, sulfur_scene_instance_updated_nodes(demo->instances[0]));
        sulfur_scene_occurrence_state selected;
        uint32_t hidden = 0U;
        for (uint32_t i = 0U; !animated && status == SULFUR_STATUS_SUCCESS && i < demo->ceiling; ++i) {
            sulfur_scene_occurrence_state state;
            status = sulfur_scene_instance_get_occurrence_state(demo->instances[0], demo->placements[i], &state);
            hidden += status == SULFUR_STATUS_SUCCESS && state.hidden ? 1U : 0U;
        }
        if (!animated && status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_instance_get_occurrence_state(demo->instances[0], demo->placements[demo->selected],
                &selected);
        }
        if (!animated && status == SULFUR_STATUS_SUCCESS && used > 0 && (size_t)used < sizeof(label)) {
            snprintf(label + used, sizeof(label) - (size_t)used, "   %u hidden   selected %s",
                hidden, selected.effective_visible ? "visible" : "not visible");
        }
        status = sulfur_graphics_draw_text(target, label, 24, 32, 15, (float)width - 48.f, white);
    }
    const char *const controls[] = {
        "S change all crowns   I lift selected tree   Tab select   +/- tree count   C capture   L restore   R reset",
        "S resize every window   I lift selected building   Tab select   C capture   L restore   R reset",
        "Left: one shared pose   Right: independent phases   Space pause   R reset",
    };
    const char *hint = animated && demo->playback.paused ?
        "Left: one shared pose   Right: independent phases   Space resume   R reset" : controls[demo->mode];
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, hint, 24, (float)height - 26, 14,
            (float)width - 48.f, white);
    }
    return status;
}


static sulfur_status open_demo(const showcase_frame *frame, unsigned mode, void **state)
{
    struct demo *demo = calloc(1, sizeof(*demo));
    *state = demo;
    if (demo == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    demo->mode = mode;
    demo->changed = true;
    return prepare(demo, frame->graphics);
}

static sulfur_status prepare_demo(void *state, const showcase_frame *frame)
{
    struct demo *demo = state;
    if (demo->mode == ANIMATION) return advance_animation(demo, frame->window != NULL ? .016 : .6);
    if (!demo->changed) return SULFUR_STATUS_SUCCESS;
    demo->changed = false;
    if (demo->capture) {
        demo->capture = false;
        sulfur_status status = demo->saved == NULL ? sulfur_scene_state_create(&demo->saved) : SULFUR_STATUS_SUCCESS;
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_capture_state(demo->instances[0], demo->saved);
        demo->saved_controls.count = demo->count;
        demo->saved_controls.selected = demo->selected;
        demo->saved_controls.shared = demo->shared;
        memcpy(demo->saved_controls.moved, demo->moved, sizeof(demo->moved));
        return status;
    }
    if (demo->restore) {
        demo->restore = false;
        demo->count = demo->saved_controls.count;
        demo->selected = demo->saved_controls.selected;
        demo->shared = demo->saved_controls.shared;
        memcpy(demo->moved, demo->saved_controls.moved, sizeof(demo->moved));
        const sulfur_status status = sulfur_scene_instance_restore_state(demo->instances[0], demo->saved);
        return status == SULFUR_STATUS_SUCCESS ? sulfur_scene_instance_update(demo->instances[0]) : status;
    }
    return apply_edits(demo);
}

static sulfur_status draw_demo(void *state, const showcase_frame *frame)
{
    return draw(state, frame->target, frame->width, frame->height);
}

static sulfur_status close_demo(void *state)
{
    struct demo *demo = state;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (unsigned i = 0; i < 2; ++i) {
        if (demo->renderers[i] != NULL) {
            const sulfur_status end = sulfur_graphics_scene_renderer_destroy(demo->renderers[i]);
            if (status == SULFUR_STATUS_SUCCESS) status = end;
        }
        sulfur_scene_instance_destroy(demo->instances[i]);
    }
    sulfur_scene_state_destroy(demo->saved);
    sulfur_scene_destroy(demo->scene);
    for (uint32_t i = 0; i < demo->mesh_count; ++i) {
        sulfur_primitive_mesh_destroy(demo->resources[i].primitive);
        free(demo->resources[i].delta);
    }
    free(demo);
    return status;
}

const showcase_demo showcase_occurrences = {
    .open = open_demo, .prepare = prepare_demo, .draw = draw_demo, .close = close_demo, .input = key,
};
