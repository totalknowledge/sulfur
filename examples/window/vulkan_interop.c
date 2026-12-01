#define _POSIX_C_SOURCE 200809L

#include "tests/integration/visual_example.h"

#include <sulfur/graphics.h>
#include <sulfur/window.h>

#include <stdalign.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "examples/window/vulkan_interop_vert_spirv.h"
#include "examples/window/vulkan_interop_frag_spirv.h"

typedef struct interop_state {
    sulfur_graphics_native native;
    sulfur_graphics_native_geometry geometry;
    VkPipelineLayout layout;
    VkPipeline pipeline;
    VkRenderPass render_pass;
    sulfur_status status;
} interop_state;

static sulfur_status create_pipeline(interop_state *state,
                                     const sulfur_graphics_recording *recording)
{
    VkDevice device = state->native.device;
    if (state->pipeline != VK_NULL_HANDLE && state->render_pass == recording->render_pass) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (state->pipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, state->pipeline, NULL);
        state->pipeline = VK_NULL_HANDLE;
    }
    if (state->layout == VK_NULL_HANDLE) {
        const VkPushConstantRange range = {
            .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
            .offset = 0U,
            .size = sizeof(float) * 8U,
        };
        const VkPipelineLayoutCreateInfo layout_info = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .pushConstantRangeCount = 1U,
            .pPushConstantRanges = &range,
        };
        if (vkCreatePipelineLayout(device, &layout_info, NULL, &state->layout) != VK_SUCCESS) {
            return SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    const VkShaderModuleCreateInfo shader_infos[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .codeSize = sizeof(vulkan_interop_vert_spirv),
            .pCode = (const uint32_t *)vulkan_interop_vert_spirv,
        },
        {
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .codeSize = sizeof(vulkan_interop_frag_spirv),
            .pCode = (const uint32_t *)vulkan_interop_frag_spirv,
        },
    };
    VkShaderModule shaders[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    if (vkCreateShaderModule(device, &shader_infos[0], NULL, &shaders[0]) != VK_SUCCESS ||
        vkCreateShaderModule(device, &shader_infos[1], NULL, &shaders[1]) != VK_SUCCESS) {
        vkDestroyShaderModule(device, shaders[0], NULL);
        vkDestroyShaderModule(device, shaders[1], NULL);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    const VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = shaders[0], .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = shaders[1], .pName = "main"},
    };
    const VkVertexInputBindingDescription binding = {
        .binding = 0U, .stride = state->geometry.vertex_stride,
        .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
    };
    const VkVertexInputAttributeDescription attributes[2] = {
        {.location = 0U, .binding = 0U, .format = VK_FORMAT_R32G32B32_SFLOAT,
         .offset = SULFUR_GRAPHICS_VERTEX_POSITION_OFFSET},
        {.location = 1U, .binding = 0U, .format = VK_FORMAT_R32G32B32A32_SFLOAT,
         .offset = SULFUR_GRAPHICS_VERTEX_COLOR_OFFSET},
    };
    const VkPipelineVertexInputStateCreateInfo vertex = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1U, .pVertexBindingDescriptions = &binding,
        .vertexAttributeDescriptionCount = 2U, .pVertexAttributeDescriptions = attributes,
    };
    const VkPipelineInputAssemblyStateCreateInfo assembly = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = state->geometry.topology,
    };
    const VkPipelineViewportStateCreateInfo viewport = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1U, .scissorCount = 1U,
    };
    const VkPipelineRasterizationStateCreateInfo raster = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f,
    };
    const VkPipelineMultisampleStateCreateInfo multisample = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    const VkPipelineDepthStencilStateCreateInfo depth = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthCompareOp = VK_COMPARE_OP_ALWAYS,
    };
    const VkPipelineColorBlendAttachmentState attachment = {
        .blendEnable = VK_TRUE,
        .srcColorBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    const VkPipelineColorBlendStateCreateInfo blend = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1U, .pAttachments = &attachment,
    };
    const VkDynamicState dynamic_states[2] = {
        VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
    };
    const VkPipelineDynamicStateCreateInfo dynamic = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 2U, .pDynamicStates = dynamic_states,
    };
    const VkGraphicsPipelineCreateInfo pipeline_info = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2U, .pStages = stages,
        .pVertexInputState = &vertex,
        .pInputAssemblyState = &assembly,
        .pViewportState = &viewport,
        .pRasterizationState = &raster,
        .pMultisampleState = &multisample,
        .pDepthStencilState = &depth,
        .pColorBlendState = &blend,
        .pDynamicState = &dynamic,
        .layout = state->layout,
        .renderPass = recording->render_pass,
        .subpass = 0U,
    };
    VkResult result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1U,
                                                 &pipeline_info, NULL, &state->pipeline);
    vkDestroyShaderModule(device, shaders[0], NULL);
    vkDestroyShaderModule(device, shaders[1], NULL);
    if (result != VK_SUCCESS) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    state->render_pass = recording->render_pass;
    return SULFUR_STATUS_SUCCESS;
}

static void record_custom(const sulfur_graphics_recording *recording, void *user)
{
    interop_state *state = user;
    if (state->status != SULFUR_STATUS_SUCCESS) {
        return;
    }
    state->status = create_pipeline(state, recording);
    if (state->status != SULFUR_STATUS_SUCCESS) {
        return;
    }
    const VkDeviceSize offset = 0U;
    const float parameters[8] = {
        0.30f, 0.90f, 1.0f, 0.90f,
        0.24f, 0.08f, 0.0f, 0.0f,
    };
    vkCmdBindPipeline(recording->command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      state->pipeline);
    vkCmdBindVertexBuffers(recording->command_buffer, 0U, 1U,
                           &state->geometry.vertices, &offset);
    if (state->geometry.index_count != 0U) {
        vkCmdBindIndexBuffer(recording->command_buffer, state->geometry.indices,
                             0U, state->geometry.index_type);
    }
    vkCmdSetViewport(recording->command_buffer, 0U, 1U, &recording->viewport);
    vkCmdSetScissor(recording->command_buffer, 0U, 1U, &recording->scissor);
    vkCmdPushConstants(recording->command_buffer, state->layout,
                       VK_SHADER_STAGE_VERTEX_BIT, 0U, sizeof(parameters), parameters);
    if (state->geometry.index_count != 0U) {
        vkCmdDrawIndexed(recording->command_buffer, state->geometry.index_count,
                         1U, 0U, 0, 0U);
    } else {
        vkCmdDraw(recording->command_buffer, state->geometry.vertex_count,
                  1U, 0U, 0U);
    }
}

static sulfur_status make_geometry(sulfur_graphics_context *graphics,
                                    sulfur_graphics_geometry **geometry)
{
    const float positions[][3] = {
        {-0.80f, -0.65f, 0.0f},
        { 0.72f, -0.65f, 0.0f},
        { 0.05f,  0.72f, 0.0f},
    };
    const float colors[][4] = {
        {1.0f, 0.24f, 0.18f, 1.0f},
        {0.98f, 0.80f, 0.20f, 1.0f},
        {0.24f, 0.74f, 1.0f, 1.0f},
    };
    const uint32_t indices[] = {0U, 1U, 2U};
    const sulfur_graphics_geometry_desc desc = {
        .positions = &positions[0][0], .position_components = 3U,
        .vertex_count = 3U, .colors = &colors[0][0],
        .indices = indices, .index_count = 3U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    return sulfur_graphics_geometry_create(graphics, &desc, geometry);
}

static sulfur_status prepare_state(sulfur_graphics_context *graphics,
                                    sulfur_graphics_geometry *geometry,
                                    interop_state *state)
{
    sulfur_status status = sulfur_graphics_get_native(graphics, &state->native);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_get_native(geometry, &state->geometry);
    }
    state->status = status;
    return status;
}

static sulfur_status draw_frame(sulfur_graphics_target *target,
                                 sulfur_graphics_geometry *geometry,
                                 interop_state *state)
{
    const sulfur_graphics_color white = {1.0f, 1.0f, 1.0f, 1.0f};
    sulfur_status status = sulfur_graphics_clear(target,
        (sulfur_graphics_color){0.08f, 0.11f, 0.17f, 1.0f});
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, -1.0f, 1.0f,
                                                  -1.0f, 1.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw(target, geometry, white);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_native(target, record_custom, state);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_mat4f model = sulfur_transform_compose_f32(
            sulfur_transform_translation_f32((sulfur_vec3f){-0.55f, 0.52f, 0.0f}),
            sulfur_transform_scale_uniform_f32(0.24f));
        status = sulfur_graphics_draw_spatial(target, geometry, white, model,
            sulfur_mat4f_identity(), sulfur_mat4f_identity(),
            (sulfur_graphics_depth_state){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rect(target, 16.0f, 16.0f, 120.0f, 12.0f,
            (sulfur_graphics_color){0.94f, 0.94f, 0.94f, 0.85f});
    }
    return status;
}

static void destroy_state(interop_state *state)
{
    if (state->native.device != VK_NULL_HANDLE) {
        vkDestroyPipeline(state->native.device, state->pipeline, NULL);
        vkDestroyPipelineLayout(state->native.device, state->layout, NULL);
    }
}

static sulfur_status run_headless(void)
{
    sulfur_graphics_context *graphics = NULL;
    sulfur_pane *pane = NULL;
    sulfur_graphics_geometry *geometry = NULL;
    sulfur_graphics_target *target = NULL;
    interop_state state = {0};
    bool frame_complete = false;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create_virtual(graphics, 256U, 256U, &pane);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = make_geometry(graphics, &geometry);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = prepare_state(graphics, geometry, &state);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_begin(pane, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_frame(target, geometry, &state);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_end(pane);
        frame_complete = status == SULFUR_STATUS_SUCCESS;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = state.status;
    }
    if (frame_complete) {
        sulfur_status end = sulfur_graphics_target_wait(target);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    destroy_state(&state);
    if (geometry != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(geometry);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    sulfur_pane_destroy(pane);
    if (graphics != NULL) {
        sulfur_status end = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    return status;
}

int main(int argc, char **argv)
{
    const bool headless = argc == 2 && strcmp(argv[1], "--headless") == 0;
    uint32_t frames = 0U;
    if (!headless && !sulfur_example_frame_options(argc, argv, &frames)) {
        fputs("Usage: vulkan_interop [--frames N | --headless]\n", stderr);
        return 2;
    }
    if (headless) {
        const sulfur_status status = run_headless();
        if (status != SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "Offscreen frame failed: %s\n", sulfur_status_string(status));
            return 1;
        }
        puts("Offscreen Vulkan frame completed.");
        return 0;
    }
    sulfur_window_context *context = NULL;
    sulfur_window *window = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_geometry *geometry = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_graphics_target *last_target = NULL;
    interop_state state = {0};
    sulfur_status status = sulfur_window_context_create(&context);
    sulfur_window_config config;
    sulfur_window_config_default(&config);
    config.title = "Sulfur Vulkan Interop";
    config.width = 800U;
    config.height = 600U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_create(context, &config, &window);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_context_get_graphics(context, &graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = make_geometry(graphics, &geometry);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = prepare_state(graphics, geometry, &state);
    }
    const struct timespec delay = {.tv_nsec = 16000000L};
    uint32_t presented = 0U;
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window) && (frames == 0U || presented < frames)) {
        status = sulfur_window_poll_events(context);
        target = NULL;
        if (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window)) {
            status = sulfur_window_frame_begin(window, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = draw_frame(target, geometry, &state);
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_window_frame_end(window);
            presented += status == SULFUR_STATUS_SUCCESS;
            if (status == SULFUR_STATUS_SUCCESS) {
                last_target = target;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = state.status;
        }
        (void)nanosleep(&delay, NULL);
    }
    if (last_target != NULL) {
        sulfur_status end = sulfur_graphics_target_wait(last_target);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    destroy_state(&state);
    sulfur_window_destroy(window);
    if (geometry != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(geometry);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    sulfur_window_context_destroy(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Vulkan interop example failed: %s\n",
                sulfur_status_string(status));
        return 1;
    }
    return 0;
}
