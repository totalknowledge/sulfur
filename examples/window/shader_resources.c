#include "examples/graphics/showcase.h"
#include "examples/window/shader_resources_comp_spirv.h"
#include "examples/window/shader_resources_vert_spirv.h"
#include "examples/window/vulkan_interop_frag_spirv.h"

#include <math.h>
#include <stdlib.h>

enum { texture_size = 64, resource_count = 4 };

typedef struct shader_resources {
    sulfur_graphics_target *source;
    sulfur_graphics_texture *rendered, *generated, *reconstructed;
    sulfur_buffer *buffers[resource_count];
    sulfur_graphics_geometry *geometry;
    sulfur_graphics_shader *compute, *draw;
} shader_resources;

static const uint64_t resource_bytes[] = {
    4U * SULFUR_GRAPHICS_VERTEX_STRIDE_WITHOUT_NORMALS, 6U * sizeof(uint32_t),
    5U * sizeof(uint32_t), 2U * sizeof(sulfur_vec4f),
};

static sulfur_status open_demo(const showcase_frame *frame, unsigned mode, void **state)
{
    (void)mode;
    shader_resources *demo = calloc(1, sizeof(*demo));
    if (demo == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *state = demo;
    sulfur_graphics_context *graphics = frame->graphics;
    sulfur_status status = sulfur_graphics_offscreen_target_create(graphics, texture_size, texture_size, &demo->source);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_target_get_texture(demo->source, &demo->rendered);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_storage_texture_create(graphics, texture_size, texture_size, SULFUR_IMAGE_RGBA8, &demo->generated);
    }
    const uint32_t usages[] = {SULFUR_BUFFER_VERTEX, SULFUR_BUFFER_INDEX, SULFUR_BUFFER_INDIRECT, SULFUR_BUFFER_UNIFORM};
    for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < resource_count; ++i) {
        status = sulfur_graphics_buffer_create(graphics, &(sulfur_buffer_description){.size = resource_bytes[i],
            .usage = SULFUR_BUFFER_STORAGE | usages[i], .preference = SULFUR_MEMORY_DEVICE}, &demo->buffers[i]);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create_from_buffers(graphics, &(sulfur_graphics_geometry_buffers){
            .vertices = demo->buffers[0], .indices = demo->buffers[1], .indirect = demo->buffers[2],
            .vertex_count = 4U, .index_count = 6U, .topology = SULFUR_GRAPHICS_TRIANGLES,
            .bounds = {{-0.20f, -0.20f, 0.0f}, {0.20f, 0.20f, 0.0f}}, .has_texcoords = true,
        }, &demo->geometry);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_shader_buffer_layout buffers[resource_count];
        for (uint32_t i = 0; i < resource_count; ++i) {
            buffers[i] = (sulfur_graphics_shader_buffer_layout){i, SULFUR_BUFFER_STORAGE, SULFUR_GRAPHICS_SHADER_WRITE};
        }
        const sulfur_graphics_shader_image_layout images[] = {{0U, SULFUR_GRAPHICS_SHADER_READ, false},
            {1U, SULFUR_GRAPHICS_SHADER_WRITE, true}};
        status = sulfur_graphics_compute_shader_create(graphics, &(sulfur_graphics_compute_shader_description){
            .shader = {shader_resources_comp_spirv, sizeof shader_resources_comp_spirv, NULL},
            .buffers = buffers, .buffer_count = resource_count, .images = images, .image_count = 2U,
            .workgroup_size = {8U, 8U, 1U}, .push_constant_size = sizeof(sulfur_mat4f),
        }, &demo->compute);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_shader_create_with_buffers(graphics, &(sulfur_graphics_shader_description){
            .kind = SULFUR_GRAPHICS_SHADER_GEOMETRY,
            .vertex = {shader_resources_vert_spirv, sizeof shader_resources_vert_spirv, NULL},
            .fragment = {vulkan_interop_frag_spirv, sizeof vulkan_interop_frag_spirv, NULL},
        }, &(sulfur_graphics_shader_buffer_binding){.buffer = demo->buffers[3],
            .size = resource_bytes[3], .usage = SULFUR_BUFFER_UNIFORM}, 1U, &demo->draw);
    }
    return status;
}

static sulfur_status prepare_demo(void *state, const showcase_frame *frame)
{
    shader_resources *demo = state;
    sulfur_status status = sulfur_graphics_begin(demo->source, texture_size, texture_size, 1U);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_graphics_clear(demo->source, (sulfur_graphics_color){0.045f, 0.31f, 0.54f, 1});
    float phase = sinf((float)frame->elapsed) * 0.075f;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rect(demo->source, 16.0f + phase * texture_size, 13.0f, 36.0f, 38.0f,
            (sulfur_graphics_color){0.84f, 0.32f, 0.085f, 1});
    }
    sulfur_status ended = sulfur_graphics_end(demo->source);
    if (status != SULFUR_STATUS_SUCCESS || ended != SULFUR_STATUS_SUCCESS) {
        return status != SULFUR_STATUS_SUCCESS ? status : ended;
    }
    sulfur_graphics_shader_buffer_binding buffers[resource_count];
    for (uint32_t i = 0; i < resource_count; ++i) {
        buffers[i] = (sulfur_graphics_shader_buffer_binding){.binding = i, .buffer = demo->buffers[i], .size = resource_bytes[i]};
    }
    const sulfur_graphics_shader_image_binding images[] = {{0U, demo->rendered, SULFUR_GRAPHICS_FILTER_NEAREST},
        {1U, demo->generated, SULFUR_GRAPHICS_FILTER_NEAREST}};
    const sulfur_mat4f transform = sulfur_mat4f_transpose(sulfur_transform_compose_f32(
        sulfur_transform_translation_f32((sulfur_vec3f){phase, 0, 0}),
        sulfur_transform_scale_f32((sulfur_vec3f){0.10f, 0.14f, 1.0f})));
    status = sulfur_graphics_shader_dispatch_compute(demo->compute, &(sulfur_graphics_shader_dispatch){
        .buffers = buffers, .buffer_count = resource_count, .images = images, .image_count = 2U,
        .workgroup_count = {texture_size / 8, texture_size / 8, 1U},
        .push_constants = &transform, .push_constant_size = sizeof(transform),
    });
    if (status != SULFUR_STATUS_SUCCESS || demo->reconstructed != NULL) {
        return status;
    }
    sulfur_graphics_texture_information info;
    status = sulfur_graphics_texture_get_information(demo->generated, &info);
    if (status == SULFUR_STATUS_SUCCESS && (info.usage & SULFUR_GRAPHICS_TEXTURE_USAGE_READBACK) == 0U) {
        status = SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_image *captured = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_read_image(demo->generated, NULL, info.pixel_format, info.color_encoding,
            &captured);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_create_from_image(frame->graphics, captured, &demo->reconstructed);
    }
    sulfur_image_destroy(captured);
    return status;
}

static sulfur_status draw_demo(void *state, const showcase_frame *frame)
{
    const shader_resources *demo = state;
    sulfur_graphics_target *target = frame->target;
    sulfur_status status = sulfur_graphics_clear(target, (sulfur_graphics_color){0.025f, 0.04f, 0.065f, 1});
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, 0, 1, 0, 1);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_shader(target, demo->geometry, &(sulfur_graphics_shader_material){
            .shader = demo->draw, .color = {1, 1, 1, 1},
        });
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, 0, (float)frame->width, 0, (float)frame->height);
    }
    const float size = (float)frame->height * 0.30f;
    const float left = (float)frame->width * 0.65f;
    const float top = (float)frame->height * 0.36f;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_masked(target, left, top, size, size, demo->generated,
            SULFUR_GRAPHICS_FILTER_NEAREST, NULL, SULFUR_GRAPHICS_FILTER_NEAREST, SULFUR_GRAPHICS_MASK_ALPHA, 1.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS && demo->reconstructed != NULL) {
        status = sulfur_graphics_draw_masked(target, left + size * 0.5f, top + size + 6.0f, size * 0.5f, size * 0.5f,
            demo->reconstructed, SULFUR_GRAPHICS_FILTER_NEAREST, NULL, SULFUR_GRAPHICS_FILTER_NEAREST,
            SULFUR_GRAPHICS_MASK_ALPHA, 1.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS && demo->reconstructed != NULL) {
        status = sulfur_graphics_draw_text(target, "Read back and recreated", left - size * 0.55f,
            top + size + 6.0f + size * 0.3f, 12.0f, 0, (sulfur_graphics_color){0.83f, 0.91f, 1, 1});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, "Indexed geometry and two GPU-positioned instances",
            (float)frame->width * 0.08f, (float)frame->height * 0.27f, 17.0f, 0,
            (sulfur_graphics_color){0.83f, 0.91f, 1, 1});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, "Rendered image processed by the shader", left, top - 18.0f,
            15.0f, 0, (sulfur_graphics_color){0.83f, 0.91f, 1, 1});
    }
    return status;
}

static sulfur_status close_demo(void *state)
{
    shader_resources *demo = state;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (demo->compute != NULL) {
        status = sulfur_graphics_shader_destroy(demo->compute);
    }
    if (demo->draw != NULL) {
        sulfur_status destroyed = sulfur_graphics_shader_destroy(demo->draw);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroyed;
        }
    }
    sulfur_graphics_geometry_release(demo->geometry);
    sulfur_graphics_texture_release(demo->generated);
    sulfur_graphics_texture_release(demo->reconstructed);
    for (size_t i = 0; i < resource_count; ++i) {
        sulfur_buffer_destroy(demo->buffers[i]);
    }
    sulfur_graphics_target_destroy(demo->source);
    free(demo);
    return status;
}

const showcase_demo showcase_shader_resources = {
    .open = open_demo, .prepare = prepare_demo, .draw = draw_demo, .close = close_demo,
};
