#include "graphics_internal.h"

#include <math.h>
#include <stdlib.h>

struct graphics_sampler_cache {
    struct graphics_sampler_cache *next;
    VkSampler sampler;
    VkSamplerCreateInfo info;
};

void graphics_destroy_material_samplers(sulfur_graphics_context *context)
{
    struct graphics_sampler_cache *entry = context->material_samplers;
    while (entry != NULL) {
        struct graphics_sampler_cache *next = entry->next;
        vkDestroySampler(context->device->logical, entry->sampler, NULL);
        free(entry);
        entry = next;
    }
    context->material_samplers = NULL;
}

static VkSamplerAddressMode address_mode(sulfur_texture_wrap requested, sulfur_texture_wrap legacy, bool repeat)
{
    const sulfur_texture_wrap wrap = requested != SULFUR_TEXTURE_WRAP_DEFAULT ? requested : legacy;
    if (wrap == SULFUR_TEXTURE_WRAP_MIRRORED_REPEAT) {
        return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    }
    return wrap == SULFUR_TEXTURE_WRAP_REPEAT || (wrap == SULFUR_TEXTURE_WRAP_DEFAULT && repeat) ?
        VK_SAMPLER_ADDRESS_MODE_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
}

static VkFilter filter_mode(sulfur_texture_filter requested, sulfur_graphics_filter legacy)
{
    return requested == SULFUR_TEXTURE_FILTER_NEAREST ||
        (requested == SULFUR_TEXTURE_FILTER_DEFAULT && legacy == SULFUR_GRAPHICS_FILTER_NEAREST) ?
        VK_FILTER_NEAREST : VK_FILTER_LINEAR;
}

VkSamplerCreateInfo graphics_material_sampler_info(sulfur_graphics_map_sampling sampling,
    sulfur_graphics_material_map map)
{
    const sulfur_texture_sampler source = sampling.sampler;
    const VkFilter mag = filter_mode(source.magnification, map.filter);
    const VkFilter min = filter_mode(source.minification, map.filter);
    const float base_level = mag == min ? 0.f : 0.25f;
    const float max_lod = source.mipmapped ?
        (source.lod_limits ? source.max_lod : VK_LOD_CLAMP_NONE) : base_level;
    return (VkSamplerCreateInfo){.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = mag, .minFilter = min,
        .mipmapMode = !source.mipmapped || source.mipmap == SULFUR_TEXTURE_FILTER_NEAREST ?
            VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR,
        .addressModeU = address_mode(source.wrap_u, sampling.wrap_u, sampling.repeat),
        .addressModeV = address_mode(source.wrap_v, sampling.wrap_v, sampling.repeat),
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .minLod = source.lod_limits ? fminf(source.min_lod, max_lod) : 0.f, .maxLod = max_lod};
}

sulfur_status graphics_material_sampler(sulfur_graphics_context *context, sulfur_graphics_map_sampling sampling,
    sulfur_graphics_material_map map, VkSampler *sampler)
{
    if (sampling.sampler.mipmapped && map.texture->mip_levels <= 1 && !map.texture->block_compressed && !map.texture->reoriented &&
        (map.texture->width > 1 || map.texture->height > 1)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const VkSamplerCreateInfo info = graphics_material_sampler_info(sampling, map);
    const VkFilter mag = info.magFilter, min = info.minFilter;
    if (info.addressModeU == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE &&
        info.addressModeV == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE && info.maxLod == 0.f && mag == min) {
        const VkSampler existing = map.texture->samplers[mag == VK_FILTER_NEAREST ?
            SULFUR_GRAPHICS_FILTER_NEAREST : SULFUR_GRAPHICS_FILTER_LINEAR];
        if (existing != VK_NULL_HANDLE || context->device == NULL) {
            *sampler = existing;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    if (context->device == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (struct graphics_sampler_cache *entry = context->material_samplers; entry != NULL; entry = entry->next) {
        const VkSamplerCreateInfo *key = &entry->info;
        if (key->magFilter == info.magFilter && key->minFilter == info.minFilter && key->mipmapMode == info.mipmapMode &&
            key->addressModeU == info.addressModeU && key->addressModeV == info.addressModeV &&
            key->minLod == info.minLod && key->maxLod == info.maxLod) {
            *sampler = entry->sampler;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    VkPhysicalDeviceProperties physical;
    vkGetPhysicalDeviceProperties(context->device->physical, &physical);
    if (2ULL * context->texture_count + context->material_sampler_count >= physical.limits.maxSamplerAllocationCount) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    struct graphics_sampler_cache *entry = malloc(sizeof(*entry));
    if (entry == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const VkResult result = vkCreateSampler(context->device->logical, &info, NULL, &entry->sampler);
    if (result != VK_SUCCESS) {
        free(entry);
        return sulfur_vk_status(result);
    }
    entry->info = info;
    entry->next = context->material_samplers;
    context->material_samplers = entry;
    ++context->material_sampler_count;
    *sampler = entry->sampler;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status graphics_material_attributes(sulfur_graphics_geometry *geometry,
    const sulfur_mesh_attribute_set *sets, uint32_t count, const sulfur_vec4f *tangents,
    struct sulfur_memory_budget *budget)
{
    if (count != 0 && sets == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t coordinates = 0;
    for (uint32_t i = 0; i < count; ++i) {
        coordinates += sets[i].kind == SULFUR_MESH_TEXCOORD && sets[i].set != 0;
    }
    const uint64_t rows = ((uint64_t)coordinates + (tangents != NULL)) * geometry->vertex_count + 1;
    if (coordinates == 0 && tangents == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (rows > (1U << 24)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const uint64_t bytes = rows * sizeof(sulfur_vec4f);
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(geometry->context->device->physical, &properties);
    if (bytes > properties.limits.maxStorageBufferRange || bytes > SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_vec4f *values = calloc((size_t)rows, sizeof(*values));
    geometry->uv_sets = coordinates != 0 ? malloc((size_t)coordinates * sizeof(*geometry->uv_sets)) : NULL;
    if (values == NULL || (coordinates != 0 && geometry->uv_sets == NULL)) {
        free(values);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    uint32_t offset = 1;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        if (sets[i].kind != SULFUR_MESH_TEXCOORD || sets[i].set == 0) {
            continue;
        }
        if (sets[i].count != geometry->vertex_count || sets[i].data == NULL) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        const sulfur_vec2f *uv = sets[i].data;
        for (uint32_t j = 0; j < geometry->vertex_count; ++j) {
            if (!isfinite(uv[j].x) || !isfinite(uv[j].y)) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            values[offset + j] = (sulfur_vec4f){uv[j].x, uv[j].y, 0, 0};
        }
        geometry->uv_sets[geometry->uv_set_count++] = sets[i].set;
        offset += geometry->vertex_count;
    }
    if (tangents != NULL && status == SULFUR_STATUS_SUCCESS) {
        geometry->tangent_offset = offset;
        for (uint32_t i = 0; i < geometry->vertex_count; ++i) {
            values[offset + i] = tangents[i];
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_buffer_description desc = {.size = bytes, .usage = SULFUR_BUFFER_STORAGE,
            .preference = SULFUR_MEMORY_HOST, .required = {.host_visible = true}, .preferred = {.host_coherent = true}};
        status = sulfur_buffer_create_budgeted(geometry->context->device, &desc, budget, &geometry->material_attributes);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_buffer_write(geometry->material_attributes, 0, values, bytes);
    }
    free(values);
    return status;
}

sulfur_status graphics_material_uv_offset(const sulfur_graphics_geometry *geometry, uint32_t set, uint32_t *offset)
{
    *offset = 0;
    if (set == 0) {
        return geometry->has_texcoords ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t i = 0; i < geometry->uv_set_count; ++i) {
        if (geometry->uv_sets[i] == set) {
            *offset = 1 + i * geometry->vertex_count;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

static void graphics_texture_generate_mips(const sulfur_graphics_texture *texture, VkCommandBuffer command)
{
    int32_t width = (int32_t)texture->width, height = (int32_t)texture->height;
    VkImageMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = texture->image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    for (uint32_t level = 1; level < texture->mip_levels; ++level) {
        barrier.subresourceRange.baseMipLevel = level - 1;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            0, 0, NULL, 0, NULL, 1, &barrier);
        const int32_t next_width = width > 1 ? width / 2 : 1;
        const int32_t next_height = height > 1 ? height / 2 : 1;
        const VkImageBlit blit = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 1},
            .srcOffsets = {{0, 0, 0}, {width, height, 1}},
            .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1},
            .dstOffsets = {{0, 0, 0}, {next_width, next_height, 1}}};
        vkCmdBlitImage(command, texture->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            texture->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            0, 0, NULL, 0, NULL, 1, &barrier);
        width = next_width;
        height = next_height;
    }
}


void graphics_texture_record_upload(const sulfur_graphics_texture *texture, VkCommandBuffer command, VkBuffer staging,
    sulfur_graphics_image_region region, VkDeviceSize offset, VkDeviceSize layer_bytes, const VkBufferImageCopy *authored)
{
    const uint32_t layers = texture->array_layers + texture->separate_data;
    const uint32_t levels = texture->mip_levels;
    const VkImageMemoryBarrier to_transfer = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = texture->initialized ? VK_ACCESS_SHADER_READ_BIT : 0U,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = texture->initialized ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                          : VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = texture->image,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, levels, 0U, layers},
    };
    vkCmdPipelineBarrier(command,
        texture->initialized ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT
                             : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, 0U, 0U, NULL, 0U, NULL,
        1U, &to_transfer);
    VkBufferImageCopy copies[2] = {{
        .bufferOffset = offset,
        .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 0U, 1U},
        .imageOffset = {(int32_t)region.x, (int32_t)region.y, 0},
        .imageExtent = {region.width, region.height, 1U},
    }};
    if (texture->separate_data) {
        copies[1] = copies[0];
        copies[1].bufferOffset = offset + layer_bytes;
        copies[1].imageSubresource.baseArrayLayer = 1U;
    }
    vkCmdCopyBufferToImage(command, staging, texture->image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, authored != NULL ? levels : layers,
                           authored != NULL ? authored : copies);
    if (authored == NULL && levels > 1U) {
        graphics_texture_generate_mips(texture, command);
    }
    const VkImageMemoryBarrier to_sample = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = texture->image,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, authored != NULL ? 0U : levels - 1U,
            authored != NULL ? levels : 1U, 0U, layers},
    };
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0U, 0U, NULL, 0U, NULL,
        1U, &to_sample);
}
