#include <sulfur/ui.h>
#include <sulfur/window.h>

#include <stdio.h>

typedef struct observations {
    uint64_t context_id;
    size_t activations;
} observations;

static sulfur_event_flow observe(const void *payload, void *user)
{
    observations *observed = user;
    const sulfur_ui_event *event = payload;
    if (event->kind == SULFUR_UI_ACTIVATED) {
        observed->context_id = event->context_id;
        ++observed->activations;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status render_pane(sulfur_pane *pane, sulfur_ui_context *ui,
    sulfur_graphics_color background, sulfur_graphics_color accent)
{
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_pane_frame_begin(pane, &target);
    bool active = status == SULFUR_STATUS_SUCCESS;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_clear(target, background);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target,
            0.0f, 320.0f, 0.0f, 200.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rounded_rect(target, 12.0f, 12.0f,
            296.0f, 176.0f, 14.0f, accent);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_render(ui, target, 1.0);
    if (active) {
        sulfur_status end = sulfur_pane_frame_end(pane);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    return status;
}

int main(void)
{
    sulfur_graphics_context *graphics = NULL;
    sulfur_pane *lower = NULL;
    sulfur_pane *upper = NULL;
    sulfur_graphics_target *composite = NULL;
    sulfur_graphics_geometry *quad = NULL;
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    sulfur_ui_context *lower_ui = NULL;
    sulfur_ui_context *upper_ui = NULL;
    sulfur_ui_button *lower_button = NULL;
    sulfur_ui_button *upper_button = NULL;
    observations observed = {0};
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create_virtual(graphics, 320U, 200U, &lower);
    }
    if (status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
        status == SULFUR_STATUS_NO_PHYSICAL_DEVICES ||
        status == SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION) {
        puts("SKIP: no Vulkan graphics device is available");
        if (graphics != NULL) (void)sulfur_graphics_context_destroy(graphics);
        return 0;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create_virtual(graphics, 320U, 200U, &upper);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(graphics, 480U, 280U,
                                                          &composite);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_context_create(NULL, &events);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_create(events, NULL, &loop);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_context_create(&input);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_input_backend_initialize(input, SULFUR_INPUT_BACKEND_APPLICATION);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_attach_event_loop(input, loop);
    sulfur_input_control control = {
        .kind = SULFUR_INPUT_CONTROL_BUTTON, .native_code = 272U,
    };
    sulfur_input_device_info device = {
        .backend = SULFUR_INPUT_BACKEND_APPLICATION,
        .classification = SULFUR_INPUT_CLASS_POINTER,
        .virtual_device = true,
    };
    sulfur_input_device_id device_id = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_input_device_register(input, &device, &control, 1U,
            &device_id);
    }
    sulfur_ui_config lower_config = {
        .events = events, .input = input, .graphics = graphics,
        .context_id = 4U, .window_id = 1U,
        .width = 320.0, .height = 200.0, .input_priority = 100,
    };
    sulfur_ui_config upper_config = lower_config;
    upper_config.context_id = 5U;
    upper_config.origin_x = 160.0;
    upper_config.origin_y = 80.0;
    upper_config.input_priority = 200;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_context_create(&lower_config, &lower_ui);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_context_create(&upper_config, &upper_ui);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_create(lower_ui, &lower_button);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_text(lower_button, "Behind");
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_bounds(lower_button,
        (sulfur_ui_rect){180.0, 100.0, 110.0, 50.0});
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_create(upper_ui, &upper_button);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_text(upper_button, "Front");
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_bounds(upper_button,
        (sulfur_ui_rect){20.0, 20.0, 110.0, 50.0});
    sulfur_event_subscription subscription = 0U;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_on(events,
        &sulfur_ui_event_type, 0, observe, &observed, &subscription);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = render_pane(lower, lower_ui,
            (sulfur_graphics_color){0.12f, 0.18f, 0.27f, 1.0f},
            (sulfur_graphics_color){0.20f, 0.37f, 0.53f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = render_pane(upper, upper_ui,
            (sulfur_graphics_color){0.18f, 0.10f, 0.25f, 0.85f},
            (sulfur_graphics_color){0.48f, 0.20f, 0.56f, 0.85f});
    }
    const float positions[] = {0.0f, 0.0f, 320.0f, 0.0f, 320.0f, 200.0f, 0.0f, 200.0f};
    const float texcoords[] = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
    const uint32_t indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
    sulfur_graphics_geometry_desc desc = {
        .positions = positions, .position_components = 2U,
        .vertex_count = 4U, .texcoords = texcoords,
        .indices = indices, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_geometry_create(graphics, &desc, &quad);
    sulfur_graphics_texture *lower_texture = NULL;
    sulfur_graphics_texture *upper_texture = NULL;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_get_texture(lower, &lower_texture);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_get_texture(upper, &upper_texture);
    bool frame_active = false;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_begin(composite, 480U, 280U, 1U);
        frame_active = status == SULFUR_STATUS_SUCCESS;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(composite,
            (sulfur_graphics_color){0.05f, 0.06f, 0.08f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(composite,
            0.0f, 480.0f, 0.0f, 280.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(composite, quad, lower_texture,
            NULL, SULFUR_GRAPHICS_FILTER_LINEAR,
            (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_mapping(composite,
            sulfur_transform_translation_f32((sulfur_vec3f){160.0f, 80.0f, 0.0f}));
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(composite, quad, upper_texture,
            NULL, SULFUR_GRAPHICS_FILTER_LINEAR,
            (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
    }
    if (frame_active) {
        sulfur_status end = sulfur_graphics_end(composite);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_target_wait(composite);
    sulfur_input_event moved = {
        .kind = SULFUR_INPUT_POINTER_MOVED, .device_id = device_id,
        .window_id = 1U, .x = 190.0, .y = 110.0,
    };
    sulfur_input_event pressed = {
        .kind = SULFUR_INPUT_BUTTON_PRESSED, .device_id = device_id,
        .window_id = 1U, .control_index = 0U,
    };
    sulfur_input_event released = pressed;
    released.kind = SULFUR_INPUT_BUTTON_RELEASED;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_publish(input, &moved);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_publish(input, &pressed);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_publish(input, &released);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_dispatch(loop, 0U, NULL);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_dispatch(loop, 0U, NULL);
    sulfur_ui_context_destroy(upper_ui);
    sulfur_ui_context_destroy(lower_ui);
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    if (quad != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(quad);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    sulfur_graphics_target_destroy(composite);
    sulfur_pane_destroy(upper);
    sulfur_pane_destroy(lower);
    if (graphics != NULL) {
        sulfur_status end = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    if (status != SULFUR_STATUS_SUCCESS || observed.activations != 1U ||
        observed.context_id != 5U) {
        fprintf(stderr, "UI panes example failed: %d, %zu activations in context %llu\n",
            status, observed.activations, (unsigned long long)observed.context_id);
        return 1;
    }
    puts("Rendered overlapping virtual panes; the front UI context received input");
    return 0;
}
