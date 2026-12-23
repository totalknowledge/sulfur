#include "graphics/graphics_internal.h"
#include <sulfur/math/hash.h>

#include "src/graphics/environment_0.inc"
#include "src/graphics/environment_1.inc"
#include "src/graphics/environment_2.inc"
#include "src/graphics/environment_3.inc"
#include "src/graphics/environment_4.inc"
#include "src/graphics/environment_5.inc"
#include "src/graphics/environment_6.inc"
#include "src/graphics/environment_7.inc"
#include "src/graphics/environment_8.inc"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define ENV_LEVELS 12U
#define ENV_DISPATCHES 32U
#define ENV_BRDF_SIZE 128U
#define ENV_BRDF_SAMPLES 256U
#define ENV_FORMAT VK_FORMAT_R32G32B32A32_SFLOAT

struct sulfur_graphics_environment_backend {
    VkDescriptorSetLayout render_layout;
    VkDescriptorSetLayout compute_layout;
    VkPipelineLayout pipeline_layout;
    VkPipeline pipelines[9];
    VkCommandPool commands;
    VkCommandBuffer command;
    VkDescriptorPool descriptors;
    VkFence fence;
    VkQueryPool queries;
    uint32_t timestamp_bits;
    float timestamp_period;
    VkSampler cube_sampler;
    VkSampler panorama_sampler;
    VkSampler repeat_sampler;
    struct sulfur_graphics_environment_image brdf;
    sulfur_graphics_geometry *quad;
};

struct environment_parameters {
    uint32_t data[4];
    uint32_t work[4];
    float color[4];
    float ground[4];
    float sun[4];
    float direction[4];
    float uv_transform[4];
    float sampling[4];
};

static_assert(sizeof(struct environment_parameters) == 128U);

struct environment_pass {
    VkImageView views[ENV_DISPATCHES * 2U];
    size_t view_count;
    sulfur_graphics_context *context;
};

sulfur_graphics_environment_settings sulfur_graphics_environment_default_settings(void)
{
    return sulfur_environment_default_settings();
}

bool sulfur_graphics_environment_settings_valid(const sulfur_graphics_environment_settings *settings)
{
    return settings == NULL || sulfur_environment_settings_valid(settings);
}

static sulfur_status environment_source(const sulfur_graphics_environment_source *source,
    sulfur_graphics_environment_source *resolved)
{
    if (source == NULL || source->type < SULFUR_GRAPHICS_ENVIRONMENT_UNIFORM ||
        (source->type > SULFUR_GRAPHICS_ENVIRONMENT_SPHERE && source->type != SULFUR_ENVIRONMENT_BACKDROP)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *resolved = *source;
    if (source->type == SULFUR_ENVIRONMENT_BACKDROP) {
        if (source->texture != NULL || source->source_sampling != NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
        const sulfur_environment_source description = {.type = source->type, .backdrop = source->backdrop,
            .image = source->image, .pixels = source->pixels};
        return sulfur_environment_source_validate(&description);
    }
    if (source->source_sampling != NULL) {
        if (source->type != SULFUR_GRAPHICS_ENVIRONMENT_SPHERE && source->type != SULFUR_GRAPHICS_ENVIRONMENT_CUBEMAP) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const uint32_t count = source->type == SULFUR_GRAPHICS_ENVIRONMENT_CUBEMAP ? 6U : 1U;
        for (uint32_t i = 0U; i < count; ++i) {
            const sulfur_graphics_map_sampling map = source->source_sampling[i];
            if ((map.transform && (!sulfur_texture_transform_valid(map.uv_transform) || fabsf(map.scale.x) > 1e6f ||
                fabsf(map.scale.y) > 1e6f || fabsf(map.offset.x) > 1e6f || fabsf(map.offset.y) > 1e6f ||
                fabsf(map.center.x) > 1e6f || fabsf(map.center.y) > 1e6f)) ||
                (map.value_range && (!isfinite(map.value_base) || !isfinite(map.value_gain) ||
                    fabsf(map.value_base) > 1e6f || fabsf(map.value_gain) > 1e6f))) return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (source->type <= SULFUR_GRAPHICS_ENVIRONMENT_PROCEDURAL) {
        if (source->texture != NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
        const sulfur_environment_source description = {
            .type = source->type, .pixels = source->pixels, .image = source->image, .color = source->color,
            .ground = source->ground, .sun_color = source->sun_color, .sun_direction = source->sun_direction,
            .sun_exponent = source->sun_exponent,
        };
        const sulfur_status status = sulfur_environment_source_validate(&description);
        resolved->sun_direction = (sulfur_vec3f){0};
        if (status == SULFUR_STATUS_SUCCESS && source->type == SULFUR_ENVIRONMENT_PROCEDURAL &&
            source->sun_exponent > 0.f) {
            return sulfur_vec3f_normalize(source->sun_direction, &resolved->sun_direction);
        }
        return status;
    }
    if (source->texture != NULL || source->image != NULL) {
        const bool cube = source->type == SULFUR_GRAPHICS_ENVIRONMENT_CUBEMAP;
        if ((!cube && source->type != SULFUR_GRAPHICS_ENVIRONMENT_PANORAMA &&
             source->type != SULFUR_GRAPHICS_ENVIRONMENT_SPHERE) ||
            (cube && source->source_sampling != NULL) || source->pixels != NULL ||
            (source->texture != NULL && source->image != NULL)) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (source->texture != NULL) {
            return source->texture->initialized && !source->texture->shadow &&
                !source->texture->release_pending &&
                source->texture->view_type == (cube ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D) ?
                SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (cube) {
            sulfur_image_layout layout;
            const sulfur_status status = sulfur_image_get_layout(source->image, &layout);
            return status == SULFUR_STATUS_SUCCESS && layout.faces == 6 && !layout.array ?
                SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
        }
        sulfur_image_information info;
        sulfur_status status = sulfur_image_get_information(source->image, &info);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        size_t stride;
        if (info.pixel_format == SULFUR_IMAGE_RGBA32F) {
            const float *pixels = NULL;
            status = sulfur_image_get_pixels_rgba32f(source->image, &pixels);
            resolved->pixels = pixels;
            resolved->encoding = SULFUR_GRAPHICS_ENVIRONMENT_RGBA32F_LINEAR;
            stride = (size_t)info.width * 4U * sizeof(float);
        } else {
            const uint8_t *pixels = NULL;
            status = sulfur_image_get_pixels(source->image, &pixels);
            resolved->pixels = pixels;
            resolved->encoding = SULFUR_GRAPHICS_ENVIRONMENT_RGBA8_SRGB;
            stride = (size_t)info.width * 4U;
        }
        if (status != SULFUR_STATUS_SUCCESS) return status;
        resolved->width = info.width;
        resolved->height = info.height;
        resolved->byte_count = info.byte_count;
        if (info.stride != stride) return SULFUR_STATUS_UNSUPPORTED;
    }
    const sulfur_environment_source description = {
        .type = resolved->type, .encoding = resolved->encoding, .pixels = resolved->pixels,
        .width = resolved->width, .height = resolved->height, .byte_count = resolved->byte_count,
    };
    return sulfur_environment_source_validate(&description);
}

sulfur_status sulfur_graphics_environment_validate(const sulfur_graphics_environment_source *source,
    const sulfur_graphics_environment_quality *quality)
{
    sulfur_graphics_environment_source resolved;
    const sulfur_status status = environment_source(source, &resolved);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const sulfur_environment_quality value = sulfur_environment_resolve_quality(quality);
    return source->type == SULFUR_ENVIRONMENT_BACKDROP ?
        sulfur_environment_backdrop_quality_validate(value) : sulfur_environment_validate_quality(value);
}

static void destroy_image(sulfur_device *device, struct sulfur_graphics_environment_image *image)
{
    vkDestroyImageView(device->logical, image->view, NULL);
    vkDestroyImage(device->logical, image->image, NULL);
    sulfur_device_free_memory(device, image->memory);
    *image = (struct sulfur_graphics_environment_image){0};
}

void sulfur_graphics_environment_backend_destroy(sulfur_graphics_context *context)
{
    struct sulfur_graphics_environment_backend *backend = context->environment_backend;
    if (backend == NULL) return;
    VkDevice device = context->device->logical;
    if (backend->quad != NULL) {
        ++context->geometry_count;
        (void)sulfur_graphics_geometry_destroy(backend->quad);
    }
    vkDestroyDescriptorPool(device, backend->descriptors, NULL);
    vkDestroyCommandPool(device, backend->commands, NULL);
    vkDestroyFence(device, backend->fence, NULL);
    vkDestroyQueryPool(device, backend->queries, NULL);
    for (size_t i = 0U; i < sizeof(backend->pipelines) / sizeof(*backend->pipelines); ++i) {
        vkDestroyPipeline(device, backend->pipelines[i], NULL);
    }
    vkDestroyPipelineLayout(device, backend->pipeline_layout, NULL);
    vkDestroyDescriptorSetLayout(device, backend->compute_layout, NULL);
    vkDestroyDescriptorSetLayout(device, backend->render_layout, NULL);
    destroy_image(context->device, &backend->brdf);
    vkDestroySampler(device, backend->cube_sampler, NULL);
    vkDestroySampler(device, backend->panorama_sampler, NULL);
    vkDestroySampler(device, backend->repeat_sampler, NULL);
    free(backend);
    context->environment_backend = NULL;
}

VkDescriptorImageInfo sulfur_graphics_environment_specular(const sulfur_graphics_environment *environment)
{
    const struct sulfur_graphics_environment_backend *backend = environment->lifetime.context->environment_backend;
    const VkImageView view = environment->images[environment->background_only ? 0 : 2].view;
    return (VkDescriptorImageInfo){backend->cube_sampler,view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
}

VkDescriptorSetLayout sulfur_graphics_environment_layout(const sulfur_graphics_context *context)
{
    return context->environment_backend->render_layout;
}

sulfur_graphics_geometry *sulfur_graphics_environment_quad(sulfur_graphics_context *context)
{
    struct sulfur_graphics_environment_backend *backend = context->environment_backend;
    if (backend->quad == NULL) {
        const float positions[] = {-1,-1,0, 1,-1,0, -1,1,0, 1,1,0};
        const float uv[] = {0,0, 1,0, 0,1, 1,1};
        const float normals[] = {0,0,1, 0,0,1, 0,0,1, 0,0,1};
        const uint32_t indices[] = {0,1,2, 2,1,3};
        const sulfur_graphics_geometry_description desc = {.positions = positions, .position_components = 3U,
            .texcoords = uv, .normals = normals, .vertex_count = 4U, .indices = indices, .index_count = 6U,
            .topology = SULFUR_GRAPHICS_TRIANGLES};
        if (sulfur_graphics_geometry_create(context, &desc, &backend->quad) == SULFUR_STATUS_SUCCESS) {
            --context->geometry_count;
        }
    }
    return backend->quad;
}

static VkResult environment_layouts(VkDevice device, struct sulfur_graphics_environment_backend *backend)
{
    VkDescriptorSetLayoutBinding bindings[4] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
    };
    VkDescriptorSetLayoutCreateInfo layout = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 3U, .pBindings = bindings};
    VkResult result = vkCreateDescriptorSetLayout(device, &layout, NULL, &backend->compute_layout);
    if (result != VK_SUCCESS) return result;
    for (uint32_t i = 0U; i < 4U; ++i) {
        bindings[i] = (VkDescriptorSetLayoutBinding){i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            1U, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
    }
    layout.bindingCount = 4U;
    result = vkCreateDescriptorSetLayout(device, &layout, NULL, &backend->render_layout);
    if (result != VK_SUCCESS) return result;
    const VkPushConstantRange range = {VK_SHADER_STAGE_COMPUTE_BIT, 0U, sizeof(struct environment_parameters)};
    const VkPipelineLayoutCreateInfo pipeline = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1U, .pSetLayouts = &backend->compute_layout,
        .pushConstantRangeCount = 1U, .pPushConstantRanges = &range};
    return vkCreatePipelineLayout(device, &pipeline, NULL, &backend->pipeline_layout);
}

static VkResult environment_pipelines(sulfur_device *owner, struct sulfur_graphics_environment_backend *backend,
    size_t first, size_t count)
{
    const VkDevice device = owner->logical;
    const VkPipelineCache cache = sulfur_device_pipeline_cache(owner);
    static const struct {const unsigned char *code; size_t size;} shaders[] = {
        {sulfur_graphics_environment_0_spirv, sizeof(sulfur_graphics_environment_0_spirv)},
        {sulfur_graphics_environment_1_spirv, sizeof(sulfur_graphics_environment_1_spirv)},
        {sulfur_graphics_environment_2_spirv, sizeof(sulfur_graphics_environment_2_spirv)},
        {sulfur_graphics_environment_3_spirv, sizeof(sulfur_graphics_environment_3_spirv)},
        {sulfur_graphics_environment_4_spirv, sizeof(sulfur_graphics_environment_4_spirv)},
        {sulfur_graphics_environment_5_spirv, sizeof(sulfur_graphics_environment_5_spirv)},
        {sulfur_graphics_environment_6_spirv, sizeof(sulfur_graphics_environment_6_spirv)},
        {sulfur_graphics_environment_7_spirv, sizeof(sulfur_graphics_environment_7_spirv)},
        {sulfur_graphics_environment_8_spirv, sizeof(sulfur_graphics_environment_8_spirv)},
    };
    for (size_t i = first; i < first + count; ++i) {
        if (backend->pipelines[i] != VK_NULL_HANDLE) continue;
        const VkShaderModuleCreateInfo shader_info = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .codeSize = shaders[i].size, .pCode = (const uint32_t *)shaders[i].code};
        VkShaderModule shader;
        sulfur_cache_entry *shader_entry;
        VkResult result = sulfur_device_acquire_shader(owner, &shader_info, &shader, &shader_entry);
        if (result != VK_SUCCESS) return result;
        const VkComputePipelineCreateInfo pipeline = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = shader, .pName = "main"},
            .layout = backend->pipeline_layout};
        result = vkCreateComputePipelines(device, cache, 1U, &pipeline, NULL, &backend->pipelines[i]);
        sulfur_device_release_shader(owner, shader, shader_entry);
        if (result != VK_SUCCESS) return result;
    }
    return VK_SUCCESS;
}

static sulfur_status prepare_backend(sulfur_graphics_context *context)
{
    if (context->environment_backend != NULL) return SULFUR_STATUS_SUCCESS;
    sulfur_device *device = context->device;
    VkFormatProperties format;
    vkGetPhysicalDeviceFormatProperties(device->physical, ENV_FORMAT, &format);
    const VkFormatFeatureFlags required = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    bool compute = false;
    for (uint32_t i = 0U; i < device->info->queue_family_count; ++i) {
        const sulfur_queue_family family = device->info->queue_families[i];
        if (family.index == device->queue_family) compute = family.compute;
    }
    if (!compute || (format.optimalTilingFeatures & required) != required) return SULFUR_STATUS_UNSUPPORTED;
    struct sulfur_graphics_environment_backend *backend = calloc(1U, sizeof(*backend));
    if (backend == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    context->environment_backend = backend;
    const VkDevice logical = device->logical;
    VkResult result = environment_layouts(logical, backend);
    const VkCommandPoolCreateInfo pool = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, .queueFamilyIndex = device->queue_family};
    if (result == VK_SUCCESS) result = vkCreateCommandPool(logical, &pool, NULL, &backend->commands);
    const VkCommandBufferAllocateInfo command = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = backend->commands, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1U};
    if (result == VK_SUCCESS) result = vkAllocateCommandBuffers(logical, &command, &backend->command);
    const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, ENV_DISPATCHES},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, ENV_DISPATCHES}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, ENV_DISPATCHES}};
    const VkDescriptorPoolCreateInfo descriptor_pool = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = ENV_DISPATCHES, .poolSizeCount = 3U, .pPoolSizes = sizes};
    if (result == VK_SUCCESS) result = vkCreateDescriptorPool(logical, &descriptor_pool, NULL, &backend->descriptors);
    const VkFenceCreateInfo fence = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (result == VK_SUCCESS) result = vkCreateFence(logical, &fence, NULL, &backend->fence);
    VkSamplerCreateInfo sampler = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .minFilter = VK_FILTER_LINEAR, .magFilter = VK_FILTER_LINEAR, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = (float)(ENV_LEVELS - 1U)};
    if (result == VK_SUCCESS) result = vkCreateSampler(logical, &sampler, NULL, &backend->cube_sampler);
    sampler.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampler.maxLod = 0.f;
    if (result == VK_SUCCESS) result = vkCreateSampler(logical, &sampler, NULL, &backend->panorama_sampler);
    sampler.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    if (result == VK_SUCCESS) result = vkCreateSampler(logical, &sampler, NULL, &backend->repeat_sampler);
    if (result == VK_SUCCESS) {
        uint32_t count = 0U;
        vkGetPhysicalDeviceQueueFamilyProperties(device->physical, &count, NULL);
        VkQueueFamilyProperties *families = calloc(count, sizeof(*families));
        if (families != NULL) {
            vkGetPhysicalDeviceQueueFamilyProperties(device->physical, &count, families);
            backend->timestamp_bits = families[device->queue_family].timestampValidBits;
            free(families);
        }
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(device->physical, &properties);
        backend->timestamp_period = properties.limits.timestampPeriod;
        if (backend->timestamp_bits != 0U) {
            const VkQueryPoolCreateInfo query = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = 5U};
            result = vkCreateQueryPool(logical, &query, NULL, &backend->queries);
        }
    }
    if (result != VK_SUCCESS) sulfur_graphics_environment_backend_destroy(context);
    return sulfur_vk_status(result);
}

static VkResult image_view(VkDevice device, const struct sulfur_graphics_environment_image *image,
    VkImageViewType type, uint32_t first, uint32_t count, VkImageView *view)
{
    const VkImageViewCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = image->image, .viewType = type, .format = ENV_FORMAT,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, first, count, 0U, type == VK_IMAGE_VIEW_TYPE_2D ? 1U : image->layers}};
    return vkCreateImageView(device, &info, NULL, view);
}

static sulfur_status create_image(sulfur_device *device, uint32_t size, uint32_t layers, uint32_t levels,
    uint64_t *remaining, struct sulfur_graphics_environment_image *image)
{
    image->layers = layers;
    image->levels = levels;
    const VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .flags = layers == 6U ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0U,
        .imageType = VK_IMAGE_TYPE_2D, .format = ENV_FORMAT, .extent = {size, size, 1U},
        .mipLevels = levels, .arrayLayers = layers, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    VkImageFormatProperties supported;
    VkResult result = vkGetPhysicalDeviceImageFormatProperties(device->physical, info.format, info.imageType,
        info.tiling, info.usage, info.flags, &supported);
    if (result != VK_SUCCESS) return sulfur_vk_status(result);
    if (size > supported.maxExtent.width || levels > supported.maxMipLevels || layers > supported.maxArrayLayers) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    result = vkCreateImage(device->logical, &info, NULL, &image->image);
    if (result != VK_SUCCESS) return sulfur_vk_status(result);
    VkMemoryRequirements memory;
    vkGetImageMemoryRequirements(device->logical, image->image, &memory);
    if (memory.size > *remaining) return SULFUR_STATUS_INVALID_RANGE;
    uint32_t index = UINT32_MAX;
    for (uint32_t i = 0U; i < device->memory_properties.memoryTypeCount; ++i) {
        if ((memory.memoryTypeBits & (1U << i)) != 0U) {
            index = i;
            if ((device->memory_properties.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0U) break;
        }
    }
    if (index == UINT32_MAX) return SULFUR_STATUS_UNSUPPORTED;
    const VkMemoryAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = memory.size, .memoryTypeIndex = index};
    result = sulfur_device_allocate_memory(device, &allocate, &image->memory);
    if (result == VK_SUCCESS) result = vkBindImageMemory(device->logical, image->image, image->memory, 0U);
    if (result == VK_SUCCESS) result = image_view(device->logical, image,
        layers == 6U ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D, 0U, levels, &image->view);
    if (result == VK_SUCCESS) {
        image->size = memory.size;
        *remaining -= memory.size;
    }
    return sulfur_vk_status(result);
}

static void transition(VkCommandBuffer command, const struct sulfur_graphics_environment_image *image,
    uint32_t level, bool ready)
{
    const VkImageMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = ready ? VK_ACCESS_SHADER_WRITE_BIT : 0U,
        .dstAccessMask = ready ? VK_ACCESS_SHADER_READ_BIT : VK_ACCESS_SHADER_WRITE_BIT,
        .oldLayout = ready ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = ready ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image->image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, 1U, 0U, image->layers}};
    vkCmdPipelineBarrier(command, ready ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        ready ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        0U, 0U, NULL, 0U, NULL, 1U, &barrier);
}

static VkResult pass_view(struct environment_pass *pass, const struct sulfur_graphics_environment_image *image,
    VkImageViewType type, uint32_t level, VkImageView *view)
{
    const VkResult result = image_view(pass->context->device->logical, image, type, level, 1U, view);
    if (result == VK_SUCCESS) pass->views[pass->view_count++] = *view;
    return result;
}

static VkResult dispatch_images(struct environment_pass *pass, unsigned mode,
    const struct environment_parameters *constants, VkImageView output_view, VkImageView input,
    sulfur_buffer *buffer, VkExtent3D extent)
{
    struct sulfur_graphics_environment_backend *backend = pass->context->environment_backend;
    VkDevice device = pass->context->device->logical;
    const VkDescriptorSetAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = backend->descriptors, .descriptorSetCount = 1U, .pSetLayouts = &backend->compute_layout};
    VkDescriptorSet set;
    VkResult result = vkAllocateDescriptorSets(device, &allocate, &set);
    if (result != VK_SUCCESS) return result;
    const VkDescriptorImageInfo output_info = {.imageView = output_view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
    VkSampler sampler = backend->cube_sampler;
    if (mode == 1U) {
        sampler = constants->data[0] != SULFUR_GRAPHICS_ENVIRONMENT_SPHERE ? backend->panorama_sampler :
            constants->sampling[2] != 0.f ? backend->repeat_sampler : backend->cube_sampler;
    }
    const VkDescriptorImageInfo input_info = {.sampler = sampler,
        .imageView = input, .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorBufferInfo storage = {.buffer = buffer != NULL ? buffer->handle : VK_NULL_HANDLE,
        .range = VK_WHOLE_SIZE};
    VkWriteDescriptorSet writes[2] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 1U,
            .descriptorCount = 1U, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &output_info},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = mode == 0U ? 2U : 0U,
            .descriptorCount = 1U, .descriptorType = mode == 0U ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER :
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &input_info, .pBufferInfo = &storage},
    };
    vkUpdateDescriptorSets(device, mode == 4U ? 1U : 2U, writes, 0U, NULL);
    VkCommandBuffer command = backend->command;
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, backend->pipelines[mode]);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, backend->pipeline_layout, 0U, 1U, &set, 0U, NULL);
    vkCmdPushConstants(command, backend->pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0U, sizeof(*constants), constants);
    vkCmdDispatch(command, (extent.width + 7U) / 8U, (extent.height + 7U) / 8U, extent.depth);
    return VK_SUCCESS;
}

static VkResult dispatch(struct environment_pass *pass, unsigned mode, const struct environment_parameters *constants,
    const struct sulfur_graphics_environment_image *output, uint32_t level, VkImageView input, sulfur_buffer *buffer)
{
    VkImageView output_view;
    VkResult result = pass_view(pass, output, VK_IMAGE_VIEW_TYPE_2D_ARRAY, level, &output_view);
    if (result == VK_SUCCESS) {
        transition(pass->context->environment_backend->command, output, level, false);
        result = dispatch_images(pass, mode, constants, output_view, input, buffer,
            (VkExtent3D){constants->work[0], constants->work[0], output->layers});
        if (result == VK_SUCCESS) {
            transition(pass->context->environment_backend->command, output, level, true);
        }
    }
    return result;
}

static VkResult submit_compute(struct sulfur_graphics_environment_backend *backend, sulfur_device *device)
{
    VkResult result = vkResetFences(device->logical, 1U, &backend->fence);
    const VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1U, .pCommandBuffers = &backend->command};
    if (result == VK_SUCCESS) {
        result = sulfur_device_queue_submit(device, 1U, &submit, backend->fence);
    }
    if (result == VK_SUCCESS) {
        result = sulfur_device_wait_fences(device, 1U, &backend->fence, VK_TRUE, UINT64_MAX);
    }
    return result;
}

static VkResult reset_compute(struct sulfur_graphics_environment_backend *backend, VkDevice device, VkResult result)
{
    const VkResult commands = vkResetCommandPool(device, backend->commands, 0U);
    const VkResult descriptors = vkResetDescriptorPool(device, backend->descriptors, 0U);
    return result != VK_SUCCESS ? result : commands != VK_SUCCESS ? commands : descriptors;
}

sulfur_status graphics_texture_reorient(sulfur_graphics_texture *texture, const sulfur_graphics_texture *source,
    const sulfur_image_layout *layout, VkFormat output_format, VkFormat input_format)
{
    sulfur_graphics_context *context = texture->context;
    sulfur_device *device = context->device;
    const bool volume = layout->dimensions == 3;
    const unsigned mode = (volume ? 7U : 5U) + (output_format == VK_FORMAT_R8G8B8A8_UNORM);
    if (input_format != source->upload_format && !source->supports_data_view) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(device->physical, &properties);
    if ((texture->width + 7U) / 8U > properties.limits.maxComputeWorkGroupCount[0] ||
        (texture->height + 7U) / 8U > properties.limits.maxComputeWorkGroupCount[1] ||
        (volume ? texture->depth : texture->array_layers) > properties.limits.maxComputeWorkGroupCount[2]) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_status status = prepare_backend(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    struct sulfur_graphics_environment_backend *backend = context->environment_backend;
    const VkDevice logical = device->logical;
    VkResult result = environment_pipelines(device, backend, mode, 1U);
    const VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    if (result == VK_SUCCESS) {
        result = vkBeginCommandBuffer(backend->command, &begin);
    }
    struct environment_pass pass = {.context = context};
    const struct sulfur_graphics_environment_image output = {.image = texture->image,
        .layers = texture->array_layers};
    VkImageView views[32][2] = {0};
    VkExtent3D extent = {texture->width, texture->height, volume ? texture->depth : texture->array_layers};
    for (uint32_t level = 0; level < texture->mip_levels && result == VK_SUCCESS; ++level) {
        VkImageViewCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = source->image, .viewType = volume ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D_ARRAY,
            .format = input_format,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, 1U, 0U, texture->array_layers}};
        result = vkCreateImageView(logical, &info, NULL, &views[level][0]);
        if (result != VK_SUCCESS) {
            break;
        }
        info.image = texture->image;
        info.format = output_format;
        result = vkCreateImageView(logical, &info, NULL, &views[level][1]);
        if (result != VK_SUCCESS) {
            break;
        }
        const struct environment_parameters constants = {.data = {extent.width, extent.height, extent.depth},
            .work = {layout->flip_x, layout->flip_y, layout->flip_z}};
        transition(backend->command, &output, level, false);
        result = dispatch_images(&pass, mode, &constants, views[level][1], views[level][0], NULL, extent);
        if (result == VK_SUCCESS) {
            transition(backend->command, &output, level, true);
        }
        if (extent.width > 1U) extent.width /= 2U;
        if (extent.height > 1U) extent.height /= 2U;
        if (volume && extent.depth > 1U) extent.depth /= 2U;
    }
    if (result == VK_SUCCESS) result = vkEndCommandBuffer(backend->command);
    if (result == VK_SUCCESS) result = submit_compute(backend, device);
    result = reset_compute(backend, logical, result);
    for (uint32_t level = 0; level < texture->mip_levels; ++level) {
        vkDestroyImageView(logical, views[level][1], NULL);
        vkDestroyImageView(logical, views[level][0], NULL);
    }
    texture->initialized = result == VK_SUCCESS;
    return sulfur_vk_status(result);
}

static void mark_time(const struct sulfur_graphics_environment_backend *backend, uint32_t index)
{
    if (backend->queries != VK_NULL_HANDLE) vkCmdWriteTimestamp(backend->command,
        index == 0U ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, backend->queries, index);
}

static void sampling_constants(sulfur_graphics_map_sampling sampling, float *transform, float *options, float *off_diagonal)
{
    const sulfur_mat3f uv = sampling.transform ? sulfur_texture_transform_matrix(sampling.uv_transform) : sulfur_mat3f_identity();
    transform[0] = uv.m[0];
    transform[1] = uv.m[4];
    transform[2] = uv.m[2];
    transform[3] = uv.m[5];
    off_diagonal[0] = uv.m[1];
    off_diagonal[1] = uv.m[3];
    options[0] = sampling.value_range ? sampling.value_base : 0.f;
    options[1] = sampling.value_range ? sampling.value_gain : 1.f;
    options[2] = sampling.repeat;
    options[3] = (sampling.nearest_u ? 1 : 0) | (sampling.nearest_v ? 2 : 0) | (sampling.flip_v ? 4 : 0);
}

static VkResult record_environment(struct environment_pass *pass, sulfur_graphics_environment *environment,
    const sulfur_graphics_environment_source *source, sulfur_graphics_environment_quality quality,
    sulfur_buffer *buffer, bool make_brdf)
{
    struct sulfur_graphics_environment_backend *backend = pass->context->environment_backend;
    const VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    VkResult result = vkBeginCommandBuffer(backend->command, &begin);
    if (result != VK_SUCCESS) return result;
    if (backend->queries != VK_NULL_HANDLE) vkCmdResetQueryPool(backend->command, backend->queries, 0U, 5U);
    mark_time(backend, 0U);
    struct environment_parameters pc = {
        .data = {(uint32_t)source->type, (uint32_t)source->encoding, source->width, source->height},
        .work = {quality.face_size},
        .color = {source->color.x, source->color.y, source->color.z},
        .ground = {source->ground.x, source->ground.y, source->ground.z},
        .sun = {source->sun_color.x, source->sun_color.y, source->sun_color.z, source->sun_exponent},
        .direction = {source->sun_direction.x, source->sun_direction.y, source->sun_direction.z},
    };
    const sulfur_graphics_map_sampling sampling = source->source_sampling != NULL ?
        source->source_sampling[0] : (sulfur_graphics_map_sampling){0};
    if (source->type >= SULFUR_ENVIRONMENT_PANORAMA) {
        sampling_constants(sampling,pc.uv_transform,pc.sampling,pc.color);
    }
    if (source->type == SULFUR_GRAPHICS_ENVIRONMENT_CUBEMAP && source->source_sampling != NULL) pc.work[1] = 72U;
    struct sulfur_graphics_environment_image *radiance = &environment->images[0];
    const bool cube = source->texture != NULL && source->type == SULFUR_GRAPHICS_ENVIRONMENT_CUBEMAP;
    if (source->texture != NULL) {
        pc.data[1] = source->texture->premultiplied;
        if (cube) {
            for (uint32_t width = source->texture->width;
                 width / 2U >= quality.face_size && pc.work[3] + 1U < source->texture->mip_levels; width /= 2U) {
                ++pc.work[3];
            }
        }
        const VkImageMemoryBarrier source_ready = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = source->texture->image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT,
                0U, cube ? source->texture->mip_levels : 1U, 0U, cube ? 6U : 1U}};
        vkCmdPipelineBarrier(backend->command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            0U, 0U, NULL, 0U, NULL, 1U, &source_ready);
    }
    result = dispatch(pass, cube ? 2U : source->texture != NULL ? 1U : 0U, &pc, radiance, 0U,
        source->texture != NULL ? source->texture->view : VK_NULL_HANDLE, buffer);
    pc.data[0] = 0U;
    for (uint32_t mip = 1U; mip < radiance->levels && result == VK_SUCCESS; ++mip) {
        VkImageView input;
        result = pass_view(pass, radiance, VK_IMAGE_VIEW_TYPE_CUBE, mip - 1U, &input);
        pc.work[0] = quality.face_size >> mip;
        if (result == VK_SUCCESS) result = dispatch(pass, 2U, &pc, radiance, mip, input, NULL);
    }
    if (result != VK_SUCCESS) return result;
    mark_time(backend, 1U);
    if (environment->background_only) {
        mark_time(backend,2U);
        mark_time(backend,3U);
        mark_time(backend,4U);
        return vkEndCommandBuffer(backend->command);
    }
    pc.data[0] = 0U;
    pc.work[0] = quality.diffuse_size;
    pc.work[1] = quality.diffuse_samples;
    const float diffuse_lod = log2f((float)quality.face_size / sqrtf((float)quality.diffuse_samples));
    pc.work[3] = diffuse_lod > 0.f ? (uint32_t)diffuse_lod : 0U;
    result = dispatch(pass, 3U, &pc, &environment->images[1], 0U, radiance->view, NULL);
    if (result != VK_SUCCESS) return result;
    mark_time(backend, 2U);
    pc.data[0] = 1U;
    pc.data[2] = quality.face_size;
    pc.work[3] = radiance->levels - 1U;
    for (uint32_t mip = 0U; mip < radiance->levels; ++mip) {
        pc.work[0] = quality.face_size >> mip;
        pc.work[1] = mip == 0U ? 0U : quality.specular_samples;
        pc.work[2] = mip;
        result = dispatch(pass, 3U, &pc, &environment->images[2], mip, radiance->view, NULL);
        if (result != VK_SUCCESS) return result;
    }
    mark_time(backend, 3U);
    if (make_brdf) {
        pc.work[0] = ENV_BRDF_SIZE;
        pc.work[1] = ENV_BRDF_SAMPLES;
        result = dispatch(pass, 4U, &pc, &backend->brdf, 0U, VK_NULL_HANDLE, NULL);
        if (result != VK_SUCCESS) return result;
    }
    mark_time(backend, 4U);
    return vkEndCommandBuffer(backend->command);
}

static void read_timings(const struct sulfur_graphics_environment_backend *backend, VkDevice device,
    bool make_brdf, sulfur_graphics_environment_stats *stats)
{
    uint64_t t[5];
    if (backend->queries == VK_NULL_HANDLE || vkGetQueryPoolResults(device, backend->queries, 0U, 5U,
        sizeof(t), t, sizeof(t[0]), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) return;
    const uint64_t mask = backend->timestamp_bits < 64U ? (UINT64_C(1) << backend->timestamp_bits) - 1U : UINT64_MAX;
    const double scale = (double)backend->timestamp_period * 1e-6;
    stats->conversion_ms = (double)((t[1] - t[0]) & mask) * scale;
    stats->diffuse_ms = (double)((t[2] - t[1]) & mask) * scale;
    stats->specular_ms = (double)((t[3] - t[2]) & mask) * scale;
    stats->brdf_ms = make_brdf ? (double)((t[4] - t[3]) & mask) * scale : 0.0;
}

static sulfur_status upload_backdrop(sulfur_device *device, const sulfur_environment_backdrop *backdrop,
    sulfur_buffer **upload)
{
    uint32_t header[4 + SULFUR_ENVIRONMENT_FACE_COUNT * 4] = {backdrop->sky_count,backdrop->ground_count};
    const float alpha = 1.f - backdrop->transparency;
    memcpy(&header[2],&alpha,sizeof(alpha));
    const unsigned sky_size = backdrop->sky_count * 4U, ground_size = backdrop->ground_count * 4U;
    const size_t start = sizeof(header)/sizeof(header[0]);
    size_t words = start + sky_size + ground_size;
    const uint8_t *pixels[SULFUR_ENVIRONMENT_FACE_COUNT] = {0};
    size_t sizes[SULFUR_ENVIRONMENT_FACE_COUNT] = {0};
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(device->physical,&properties);
    const size_t limit = properties.limits.maxStorageBufferRange / sizeof(uint32_t);
    for (unsigned face = 0; face < SULFUR_ENVIRONMENT_FACE_COUNT; ++face) {
        const sulfur_image *image = backdrop->faces[face];
        if (image == NULL) continue;
        sulfur_image_information info;
        sulfur_status status = sulfur_image_get_information(image,&info);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_image_get_pixels(image,&pixels[face]);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (info.stride != (size_t)info.width * 4U || info.pixel_format != SULFUR_IMAGE_RGBA8 ||
            words > limit || info.byte_count / 4U > limit - words) return SULFUR_STATUS_INVALID_RANGE;
        uint32_t *entry = &header[4 + 4*face];
        entry[0] = (uint32_t)words;
        entry[1] = info.width;
        entry[2] = info.height;
        entry[3] = ((backdrop->nearest_faces >> face) & 1U) | (((backdrop->bottom_up_faces >> face) & 1U) << 1);
        sizes[face] = info.byte_count;
        words += info.byte_count / 4U;
    }
    const sulfur_buffer_description desc = {.size = words * sizeof(uint32_t), .usage = SULFUR_BUFFER_STORAGE,
        .preference = SULFUR_MEMORY_HOST, .required = {.host_visible = true}, .preferred = {.host_coherent = true}};
    sulfur_status status = sulfur_buffer_create_on_device(device,&desc,upload);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_buffer_write(*upload,0,header,sizeof(header));
    float *stops = status == SULFUR_STATUS_SUCCESS && sky_size + ground_size != 0 ?
        malloc((sky_size + ground_size) * sizeof(*stops)) : NULL;
    if (status == SULFUR_STATUS_SUCCESS && stops == NULL && sky_size + ground_size != 0) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (unsigned i = 0; i < backdrop->sky_count + backdrop->ground_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_environment_color_stop stop = i < backdrop->sky_count ? backdrop->sky[i] :
            backdrop->ground[i-backdrop->sky_count];
        memcpy(stops + 4*i,(float[]){stop.color.x,stop.color.y,stop.color.z,stop.angle},4*sizeof(float));
    }
    if (status == SULFUR_STATUS_SUCCESS && stops != NULL) {
        status = sulfur_buffer_write(*upload,sizeof(header),stops,(sky_size + ground_size)*sizeof(*stops));
    }
    free(stops);
    for (unsigned i = 0; i < SULFUR_ENVIRONMENT_FACE_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        if (sizes[i] != 0) status = sulfur_buffer_write(*upload,header[4+4*i]*sizeof(uint32_t),pixels[i],sizes[i]);
    }
    return status;
}

static sulfur_status preprocess(sulfur_graphics_environment *environment, const sulfur_graphics_environment_source *source,
    sulfur_graphics_environment_quality quality)
{
    sulfur_graphics_context *context = environment->lifetime.context;
    struct sulfur_graphics_environment_backend *backend = context->environment_backend;
    sulfur_device *device = context->device;
    sulfur_buffer *upload = NULL;
    if (environment->background_only) {
        const sulfur_status status = upload_backdrop(device,source->backdrop,&upload);
        if (status != SULFUR_STATUS_SUCCESS) {
            sulfur_buffer_destroy(upload);
            return status;
        }
    } else if (source->texture == NULL) {
        const uint32_t dummy = 0U;
        const bool has_pixels = source->type >= SULFUR_GRAPHICS_ENVIRONMENT_PANORAMA;
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(device->physical, &properties);
        const size_t pixel_size = has_pixels ? source->byte_count : sizeof(dummy);
        float face_parameters[6][12] = {0};
        const size_t header_size = source->type == SULFUR_GRAPHICS_ENVIRONMENT_CUBEMAP && source->source_sampling != NULL ?
            sizeof(face_parameters) : 0U;
        if (pixel_size > properties.limits.maxStorageBufferRange ||
            header_size > properties.limits.maxStorageBufferRange-pixel_size) return SULFUR_STATUS_INVALID_RANGE;
        const sulfur_buffer_description desc = {.size = pixel_size+header_size, .usage = SULFUR_BUFFER_STORAGE, .preference = SULFUR_MEMORY_HOST,
            .required = {.host_visible = true}, .preferred = {.host_coherent = true}};
        sulfur_status status = sulfur_buffer_create_on_device(device, &desc, &upload);
        if (status == SULFUR_STATUS_SUCCESS && header_size != 0U) {
            for (unsigned i = 0U; i < 6U; ++i) {
                sampling_constants(source->source_sampling[i],face_parameters[i],face_parameters[i]+4U,
                    face_parameters[i]+8U);
            }
            status = sulfur_buffer_write(upload,0U,face_parameters,header_size);
        }
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_buffer_write(upload,header_size,
            has_pixels ? source->pixels : &dummy,pixel_size);
        if (status != SULFUR_STATUS_SUCCESS) {
            sulfur_buffer_destroy(upload);
            return status;
        }
    }
    const bool make_brdf = !environment->background_only && backend->brdf.view == VK_NULL_HANDLE;
    if (make_brdf) {
        uint64_t remaining = UINT64_MAX;
        const sulfur_status status = create_image(device, ENV_BRDF_SIZE, 1U, 1U, &remaining, &backend->brdf);
        if (status != SULFUR_STATUS_SUCCESS) {
            sulfur_buffer_destroy(upload);
            destroy_image(device, &backend->brdf);
            return status;
        }
    }
    struct environment_pass pass = {.context = context};
    VkResult result = record_environment(&pass, environment, source, quality, upload, make_brdf);
    if (result == VK_SUCCESS) result = submit_compute(backend, device);
    if (result == VK_SUCCESS) read_timings(backend, device->logical, make_brdf, &environment->stats);
    result = reset_compute(backend, device->logical, result);
    for (size_t i = 0U; i < pass.view_count; ++i) vkDestroyImageView(device->logical, pass.views[i], NULL);
    sulfur_buffer_destroy(upload);
    if (result != VK_SUCCESS && make_brdf) destroy_image(device, &backend->brdf);
    return sulfur_vk_status(result);
}

static sulfur_status render_descriptors(sulfur_graphics_environment *environment)
{
    sulfur_graphics_context *context = environment->lifetime.context;
    struct sulfur_graphics_environment_backend *backend = context->environment_backend;
    const VkDevice device = context->device->logical;
    const VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4U};
    const VkDescriptorPoolCreateInfo pool = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1U, .poolSizeCount = 1U, .pPoolSizes = &size};
    VkResult result = vkCreateDescriptorPool(device, &pool, NULL, &environment->pool);
    if (result != VK_SUCCESS) return sulfur_vk_status(result);
    const VkDescriptorSetAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = environment->pool, .descriptorSetCount = 1U, .pSetLayouts = &backend->render_layout};
    result = vkAllocateDescriptorSets(device, &allocate, &environment->set);
    if (result != VK_SUCCESS) return sulfur_vk_status(result);
    if (environment->background_only) {
        result = image_view(device,&environment->images[0],VK_IMAGE_VIEW_TYPE_2D,0,1,&environment->backdrop_view);
        if (result != VK_SUCCESS) return sulfur_vk_status(result);
    }
    VkDescriptorImageInfo images[4];
    VkWriteDescriptorSet writes[4];
    for (uint32_t i = 0U; i < 4U; ++i) {
        const VkImageView view = environment->background_only ?
            (i == 3U ? environment->backdrop_view : environment->images[0].view) :
            (i < 3U ? environment->images[i].view : backend->brdf.view);
        images[i] = (VkDescriptorImageInfo){backend->cube_sampler,view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        writes[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = environment->set,
            .dstBinding = i, .descriptorCount = 1U, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &images[i]};
    }
    vkUpdateDescriptorSets(device, 4U, writes, 0U, NULL);
    environment->stats.shared_brdf_bytes = environment->background_only ? 0 : backend->brdf.size;
    return SULFUR_STATUS_SUCCESS;
}

static void release_environment(sulfur_graphics_environment *environment)
{
    if (environment->resident != NULL) {
        sulfur_cache_release(environment->resident);
        return;
    }
    const VkDevice device = environment->lifetime.context->device->logical;
    vkDestroyDescriptorPool(device, environment->pool, NULL);
    vkDestroyImageView(device,environment->backdrop_view,NULL);
    for (size_t i = 0U; i < 3U; ++i) destroy_image(environment->lifetime.context->device, &environment->images[i]);
}

static sulfur_status build_environment(sulfur_graphics_environment *environment,
    const sulfur_graphics_environment_source *input, const sulfur_graphics_environment_quality *requested)
{
    sulfur_graphics_environment_source source;
    sulfur_status status = environment_source(input, &source);
    const sulfur_graphics_environment_quality quality = sulfur_environment_resolve_quality(requested);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    environment->background_only = source.type == SULFUR_ENVIRONMENT_BACKDROP;
    status = environment->background_only ? sulfur_environment_backdrop_quality_validate(quality) :
        sulfur_environment_validate_quality(quality);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_graphics_context *context = environment->lifetime.context;
    if (source.texture != NULL) {
        if (source.texture->context != context) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (source.texture->frame_references != 0U ||
            (source.texture->owner_target != NULL && source.texture->owner_target->frame_active)) {
            return SULFUR_STATUS_RESOURCE_BUSY;
        }
    }
    status = graphics_select_device(context, VK_NULL_HANDLE);
    if (status == SULFUR_STATUS_SUCCESS) status = prepare_backend(context);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_vk_status(environment_pipelines(context->device,context->environment_backend,
            0U, environment->background_only ? 1U : 5U));
    }
    if (status != SULFUR_STATUS_SUCCESS) return status;
    uint32_t levels = 1U;
    for (uint32_t size = quality.face_size; size > 1U; size /= 2U) ++levels;
    uint64_t remaining = quality.max_gpu_bytes != 0U ? quality.max_gpu_bytes : UINT64_MAX;
    const size_t images = environment->background_only ? 1 : 3;
    for (size_t i = 0U; i < images && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = create_image(context->device, i == 1U ? quality.diffuse_size : quality.face_size,
            6U, i == 1U || environment->background_only ? 1U : levels, &remaining, &environment->images[i]);
        environment->stats.image_bytes += environment->images[i].size;
    }
    sulfur_graphics_texture *temporary = NULL;
    if (status == SULFUR_STATUS_SUCCESS && source.type == SULFUR_GRAPHICS_ENVIRONMENT_CUBEMAP && source.image != NULL) {
        status = sulfur_graphics_texture_create_from_image(context, source.image, &temporary);
        source.texture = temporary;
    }
    if (status == SULFUR_STATUS_SUCCESS) status = preprocess(environment, &source, quality);
    if (temporary != NULL) {
        sulfur_graphics_texture_release_idle(temporary);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = render_descriptors(environment);
    if (status != SULFUR_STATUS_SUCCESS) release_environment(environment);
    return status;
}

struct environment_request {
    sulfur_graphics_context *context;
    const sulfur_graphics_environment_source *source;
    const sulfur_graphics_environment_quality *quality;
    bool created;
};

struct environment_resource {
    sulfur_graphics_environment environment;
    sulfur_image *images[SULFUR_ENVIRONMENT_FACE_COUNT + 1U];
};

static sulfur_status destroy_cached_environment(void *object)
{
    struct environment_resource *resource = object;
    const VkResult idle = sulfur_device_queue_wait_idle(resource->environment.lifetime.context->device);
    if (idle != VK_SUCCESS && idle != VK_ERROR_DEVICE_LOST) {
        return sulfur_vk_status(idle);
    }
    release_environment(&resource->environment);
    for (size_t i = 0; i < sizeof(resource->images) / sizeof(*resource->images); ++i) {
        sulfur_image_destroy(resource->images[i]);
    }
    free(resource);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status create_cached_environment(void *user, void **object, size_t *bytes)
{
    struct environment_request *request = user;
    struct environment_resource *resource = calloc(1, sizeof(*resource));
    if (resource == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    resource->environment.lifetime.context = request->context;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (request->source->image != NULL) {
        status = sulfur_image_retain(request->source->image, &resource->images[0]);
    }
    if (request->source->type == SULFUR_ENVIRONMENT_BACKDROP) {
        for (size_t i = 0; i < SULFUR_ENVIRONMENT_FACE_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
            const sulfur_image *face = request->source->backdrop->faces[i];
            if (face != NULL) {
                status = sulfur_image_retain(face, &resource->images[i + 1U]);
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = build_environment(&resource->environment, request->source, request->quality);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const uint64_t images = resource->environment.stats.image_bytes;
        *bytes = images <= SIZE_MAX - sizeof(*resource) ? (size_t)images + sizeof(*resource) : SIZE_MAX;
        *object = resource;
        request->created = true;
    } else {
        for (size_t i = 0; i < sizeof(resource->images) / sizeof(*resource->images); ++i) {
            sulfur_image_destroy(resource->images[i]);
        }
        free(resource);
    }
    return status;
}

static sulfur_status prepare_environment(sulfur_graphics_environment *environment,
    const sulfur_graphics_environment_source *input, const sulfur_graphics_environment_quality *requested)
{
    sulfur_graphics_environment_source source;
    sulfur_status status = environment_source(input, &source);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_graphics_context *context = environment->lifetime.context;
    if (source.texture != NULL) {
        if (source.texture->context != context) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (source.texture->frame_references != 0U ||
            (source.texture->owner_target != NULL && source.texture->owner_target->frame_active)) {
            return SULFUR_STATUS_RESOURCE_BUSY;
        }
    }
    const sulfur_graphics_environment_quality quality = sulfur_environment_resolve_quality(requested);
    const uint64_t properties[] = {source.type, source.encoding, source.width, source.height, source.byte_count,
        (uintptr_t)source.image, (uintptr_t)source.texture, source.texture != NULL ? source.texture->revision : 0U,
        quality.face_size, quality.diffuse_size, quality.diffuse_samples, quality.specular_samples,
        quality.max_gpu_bytes, quality.max_sample_evaluations, source.source_sampling != NULL};
    const float colors[] = {source.color.x, source.color.y, source.color.z, source.ground.x, source.ground.y,
        source.ground.z, source.sun_color.x, source.sun_color.y, source.sun_color.z, source.sun_direction.x,
        source.sun_direction.y, source.sun_direction.z, source.sun_exponent};
    sulfur_sha256_stream hash;
    (void)sulfur_sha256_init(&hash);
    (void)sulfur_sha256_update(&hash, properties, sizeof(properties));
    (void)sulfur_sha256_update(&hash, colors, sizeof(colors));
    if (source.pixels != NULL && source.image == NULL) {
        (void)sulfur_sha256_update(&hash, source.pixels, source.byte_count);
    }
    if (source.source_sampling != NULL) {
        const size_t count = source.type == SULFUR_ENVIRONMENT_CUBEMAP ? 6U : 1U;
        (void)sulfur_sha256_update(&hash, source.source_sampling, count * sizeof(*source.source_sampling));
    }
    if (source.type == SULFUR_ENVIRONMENT_BACKDROP) {
        const sulfur_environment_backdrop *backdrop = source.backdrop;
        const uint32_t counts[] = {backdrop->sky_count, backdrop->ground_count, backdrop->nearest_faces,
            backdrop->bottom_up_faces};
        (void)sulfur_sha256_update(&hash, counts, sizeof(counts));
        (void)sulfur_sha256_update(&hash, &backdrop->transparency, sizeof(backdrop->transparency));
        (void)sulfur_sha256_update(&hash, backdrop->sky, backdrop->sky_count * sizeof(*backdrop->sky));
        (void)sulfur_sha256_update(&hash, backdrop->ground, backdrop->ground_count * sizeof(*backdrop->ground));
        (void)sulfur_sha256_update(&hash, backdrop->faces, sizeof(backdrop->faces));
    }
    sulfur_sha256_digest digest;
    status = sulfur_sha256_finish(&hash, &digest);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    char key[sizeof("environment:") + 2U * sizeof(digest.bytes)] = "environment:";
    const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(digest.bytes); ++i) {
        key[sizeof("environment:") - 1U + 2U * i] = hex[digest.bytes[i] >> 4U];
        key[sizeof("environment:") + 2U * i] = hex[digest.bytes[i] & 15U];
    }
    struct environment_request request = {context, input, requested, false};
    const struct graphics_resource_request resource_request = {&request, create_cached_environment,
        destroy_cached_environment};
    sulfur_cache_entry *entry;
    status = graphics_resource_acquire(context, key, &resource_request, &entry);
    if (status == SULFUR_STATUS_SUCCESS) {
        const struct environment_resource *resource = graphics_resource_object(entry);
        *environment = resource->environment;
        environment->resident = entry;
        if (!request.created) {
            environment->stats.conversion_ms = 0.;
            environment->stats.diffuse_ms = 0.;
            environment->stats.specular_ms = 0.;
            environment->stats.brdf_ms = 0.;
        }
    }
    return status;
}

sulfur_status sulfur_graphics_environment_create(sulfur_graphics_context *context,
    const sulfur_graphics_environment_source *source, const sulfur_graphics_environment_quality *quality,
    sulfur_graphics_environment **out)
{
    if (out == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *out = NULL;
    if (context == NULL || context->texture_count == UINT32_MAX) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_graphics_environment *environment = calloc(1U, sizeof(*environment));
    if (environment == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    environment->lifetime.context = context;
    const sulfur_status status = prepare_environment(environment, source, quality);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(environment);
        return status;
    }
    environment->lifetime.initialized = true;
    environment->lifetime.revision = ++context->resource_revision;
    ++context->texture_count;
    *out = environment;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_environment_replace(sulfur_graphics_environment *environment,
    const sulfur_graphics_environment_source *source, const sulfur_graphics_environment_quality *quality)
{
    if (environment == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (environment->lifetime.frame_references != 0U) return SULFUR_STATUS_RESOURCE_BUSY;
    sulfur_graphics_environment replacement = {.lifetime.context = environment->lifetime.context};
    const sulfur_status status = prepare_environment(&replacement, source, quality);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    graphics_texture_invalidate(&environment->lifetime);
    release_environment(environment);
    replacement.lifetime = environment->lifetime;
    replacement.lifetime.revision = ++environment->lifetime.context->resource_revision;
    *environment = replacement;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_environment_destroy(sulfur_graphics_environment *environment)
{
    if (environment == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (environment->lifetime.frame_references != 0U) return SULFUR_STATUS_RESOURCE_BUSY;
    const VkResult result = sulfur_device_queue_wait_idle(environment->lifetime.context->device);
    if (result != VK_SUCCESS && result != VK_ERROR_DEVICE_LOST) return sulfur_vk_status(result);
    graphics_texture_invalidate(&environment->lifetime);
    release_environment(environment);
    --environment->lifetime.context->texture_count;
    free(environment);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_environment_get_stats(const sulfur_graphics_environment *environment,
    sulfur_graphics_environment_stats *stats)
{
    if (environment == NULL || stats == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *stats = environment->stats;
    return SULFUR_STATUS_SUCCESS;
}
