#define _POSIX_C_SOURCE 200809L
#include "platform/platform_internal.h"
#include <sulfur/math/arithmetic.h>
#include <sulfur/mesh.h>
#include "format/image/image_internal.h"
#include "graphics_internal.h"
#include "graphics/custom_draw_vert_spirv.h"
#include "graphics/custom_post_vert_spirv.h"
#include "compute/compute_internal.h"
#include "graphics/draw_vert_spirv.h"
#include "graphics/primitive_vert_spirv.h"
#include "graphics/draw_frag_spirv.h"
#include "graphics/geometry_vert_spirv.h"
#include "graphics/geometry_frag_spirv.h"
#include "graphics/texture_vert_spirv.h"
#include "graphics/texture_frag_spirv.h"
#include "graphics/normal_vert_spirv.h"
#include "graphics/normal_frag_spirv.h"
#include "graphics/composite_frag_spirv.h"
#include "graphics/post_frag_spirv.h"
#include "graphics/material_unlit_vert_spirv.h"
#include "graphics/material_unlit_frag_spirv.h"
#include "graphics/material_traditional_vert_spirv.h"
#include "graphics/material_traditional_frag_spirv.h"
#include "graphics/material_lighting_vert_spirv.h"
#include "graphics/material_lighting_frag_spirv.h"
#include "graphics/material_traditional_basic_frag_spirv.h"
#include "graphics/material_lighting_basic_frag_spirv.h"
#include "graphics/material_shadow_vert_spirv.h"
#include "graphics/material_shadow_opaque_vert_spirv.h"
#include "graphics/material_shadow_frag_spirv.h"
#include "graphics/material_environment_traditional_frag_spirv.h"
#include "graphics/material_environment_lighting_frag_spirv.h"
#include "graphics/material_environment_lighting_layers_frag_spirv.h"
#include "graphics/material_lighting_layers_frag_spirv.h"
#include "graphics/material_lighting_layers_vert_spirv.h"
#include "graphics/material_lighting_optical_vert_spirv.h"
#include "graphics/material_lighting_optical_frag_spirv.h"
#include "graphics/material_environment_lighting_optical_frag_spirv.h"
#include "graphics/material_lighting_packed_vert_spirv.h"
#include "graphics/material_lighting_packed_frag_spirv.h"
#include "graphics/material_environment_lighting_packed_frag_spirv.h"
#include "graphics/material_pack_spirv.h"
#include "graphics/optical_depth_spirv.h"
#include "graphics/material_lighting_optical_compact_vert_spirv.h"
#include "graphics/material_lighting_optical_compact_frag_spirv.h"
#include "graphics/material_environment_lighting_optical_compact_frag_spirv.h"
#include "graphics/material_environment_lighting_optical_minimal_frag_spirv.h"

#include <math.h>
#include <limits.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct graphics_normal_push {
    sulfur_mat4f transform;
    float normal_rows[3][4];
    float clip[4];
};

static_assert(sizeof(struct graphics_normal_push) == 128U);

struct graphics_material_push {
    sulfur_mat4f transform;
    float clip[4];
    uint32_t base;
    uint32_t srgb_attachment;
    float point_size;
    uint32_t instance_data_offset;
    float transmission_transform[4];
    uint32_t transmission_encoding;
    uint32_t packed_material_offset;
    uint32_t optical_order_key, optical_order_index;
};

static_assert(sizeof(struct graphics_material_push) == 128U);

static void graphics_capture_soft_depth(sulfur_graphics_target *target, bool optical);

static void graphics_shader_ref(sulfur_graphics_shader *shader, const sulfur_graphics_shader_inputs *inputs);
static void graphics_shader_unref(sulfur_graphics_shader *shader, const sulfur_graphics_shader_inputs *inputs);
static void graphics_release_texture_reference(sulfur_graphics_texture *texture);
static void graphics_destroy_post(sulfur_graphics_target *target);
static sulfur_status graphics_prepare_post(sulfur_graphics_target *target);

static sulfur_status graphics_result(VkResult result)
{
    return result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR
        ? SULFUR_STATUS_SUCCESS : sulfur_vk_status(result);
}

struct graphics_cached_resource {
    void *object;
    sulfur_status (*destroy)(void *object);
};

static sulfur_status load_graphics_resource(void *user, sulfur_cache *cache, sulfur_cache_entry *entry,
    const char *key, void **object, size_t *bytes)
{
    (void)cache;
    (void)entry;
    sulfur_graphics_context *context = user;
    const struct graphics_resource_request *request = context->resource_request;
    struct graphics_cached_resource *resource = calloc(1, sizeof(*resource));
    if (resource == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_status status = request->create(request->user, &resource->object, bytes);
    if (status == SULFUR_STATUS_SUCCESS) {
        resource->destroy = request->destroy;
        *object = resource;
        const size_t overhead = sizeof(*resource) + strlen(key) + 1U;
        *bytes = *bytes <= SIZE_MAX - overhead ? *bytes + overhead : SIZE_MAX;
    } else {
        free(resource);
    }
    return status;
}

static sulfur_status destroy_graphics_resource(void *user, void *object)
{
    (void)user;
    struct graphics_cached_resource *resource = object;
    const sulfur_status status = resource->destroy(resource->object);
    if (status == SULFUR_STATUS_SUCCESS) {
        free(resource);
    }
    return status;
}

sulfur_status graphics_resource_acquire(sulfur_graphics_context *context, const char *key,
    const struct graphics_resource_request *request, sulfur_cache_entry **entry)
{
    if (context->resources == NULL) {
        sulfur_status status = graphics_select_device(context, VK_NULL_HANDLE);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        const sulfur_cache_description desc = {.budget_bytes = sulfur_scheduler_graphics_cache_budget(context->device)};
        status = sulfur_cache_create(&desc, &context->resources);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        const sulfur_cache_class cls = {.name = "graphics resource", .load = load_graphics_resource,
            .destroy = destroy_graphics_resource, .user = context};
        status = sulfur_cache_register_class(context->resources, &cls, &context->resource_class);
        if (status != SULFUR_STATUS_SUCCESS) {
            (void)sulfur_cache_destroy(context->resources);
            context->resources = NULL;
            return status;
        }
    }
    const struct graphics_resource_request *previous = context->resource_request;
    context->resource_request = request;
    const sulfur_status status = sulfur_cache_acquire(context->resources, context->resource_class, key, entry);
    context->resource_request = previous;
    return status;
}

void *graphics_resource_object(const sulfur_cache_entry *entry)
{
    const struct graphics_cached_resource *cached = sulfur_cache_entry_object(entry);
    return cached != NULL ? cached->object : NULL;
}

sulfur_status sulfur_graphics_context_create(sulfur_graphics_context **context)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *context = NULL;
    sulfur_graphics_context *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = sulfur_device_init_graphics(&created->device_context);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        return status;
    }
    *context = created;
    return SULFUR_STATUS_SUCCESS;
}

void graphics_mesh_clear_image_requirements(sulfur_graphics_context *context)
{
    if (context == NULL) {
        return;
    }
    free(context->mesh_image_requirements);
    context->mesh_image_requirements = NULL;
    context->mesh_image_requirement_images = NULL;
    context->mesh_image_requirement_materials = NULL;
    context->mesh_image_requirement_image_count = 0U;
    context->mesh_image_requirement_material_count = 0U;
}

sulfur_status sulfur_graphics_context_destroy(sulfur_graphics_context *context)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (context->target_count != 0U || context->geometry_count != context->cached_geometry_count ||
        context->scene_renderer_count != 0U ||
        context->texture_count - context->cached_texture_count != (context->material_neutral != NULL ? 1U : 0U) ||
        context->font_count != 0U || context->shader_count != 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (context->resources != NULL) {
        const sulfur_status status = sulfur_cache_destroy(context->resources);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        context->resources = NULL;
    }
    if (context->device != NULL) {
        if (context->material_neutral != NULL) {
            sulfur_status status = sulfur_graphics_texture_destroy(context->material_neutral);
            if (status == SULFUR_STATUS_DEVICE_LOST) {
                fprintf(stderr, "Sulfur Graphics cleanup after device loss\n");
                sulfur_graphics_texture_release_idle(context->material_neutral);
            } else if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            context->material_neutral = NULL;
        }
        vkDestroyPipeline(context->device->logical, context->optical_depth_pipeline, NULL);
        vkDestroyPipeline(context->device->logical, context->material_pack_pipeline, NULL);
        vkDestroyPipelineLayout(context->device->logical, context->material_pack_pipeline_layout, NULL);
        vkDestroyDescriptorSetLayout(context->device->logical, context->material_pack_layout, NULL);
        graphics_destroy_material_samplers(context);
        for (unsigned i = 0U; i < GRAPHICS_MATERIAL_LAYOUT_COUNT; ++i) {
            vkDestroyDescriptorSetLayout(context->device->logical, context->material_descriptor_layout[i], NULL);
            context->material_descriptor_layout[i] = VK_NULL_HANDLE;
        }
        if (context->texture_descriptor_layout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(context->device->logical,
                                         context->texture_descriptor_layout, NULL);
            context->texture_descriptor_layout = VK_NULL_HANDLE;
        }
        sulfur_graphics_environment_backend_destroy(context);
        sulfur_status status = sulfur_device_close(context->device);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    free(context->preferences);
    sulfur_graphics_font_release(&context->symbol_font);
    sulfur_graphics_font_release(&context->font);
    sulfur_device_destroy(context->device_context);
    graphics_mesh_clear_image_requirements(context);
    free(context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_get_native(const sulfur_graphics_context *context,
                                         sulfur_graphics_native *native)
{
    if (context == NULL || native == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *native = (sulfur_graphics_native){
        .instance = context->device_context->instance,
        .physical_device = context->device != NULL ? context->device->physical : VK_NULL_HANDLE,
        .device = context->device != NULL ? context->device->logical : VK_NULL_HANDLE,
        .queue = context->device != NULL ? context->device->queue : VK_NULL_HANDLE,
        .queue_family = context->device != NULL ? context->device->queue_family : UINT32_MAX,
    };
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_get_device(sulfur_graphics_context *context,
                                         sulfur_device **borrowed_device)
{
    if (context == NULL || borrowed_device == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *borrowed_device = context->device;
    return context->device != NULL ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_UNSUPPORTED;
}

sulfur_status sulfur_graphics_set_retention_preference(sulfur_graphics_context *context,
                                                       float preference)
{
    if (context == NULL || !isfinite(preference) ||
        preference < 0.0f || preference > 1.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    context->retention_preference = preference;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_get_retention_preference(
    const sulfur_graphics_context *context, float *preference)
{
    if (context == NULL || preference == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *preference = context->retention_preference;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status graphics_geometry_upload_fog(sulfur_graphics_geometry *geometry, const float *depths,
    struct sulfur_memory_budget *budget)
{
    if (depths == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    for (uint32_t i = 0; i < geometry->vertex_count; ++i) {
        if (!(depths[i] >= 0.0f && depths[i] <= 1.0f)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    const sulfur_buffer_description desc = {.size = (uint64_t)geometry->vertex_count * sizeof(*depths),
        .usage = SULFUR_BUFFER_VERTEX, .preference = SULFUR_MEMORY_HOST,
        .required = {.host_visible = true}, .preferred = {.host_coherent = true}};
    sulfur_status status = sulfur_buffer_create_budgeted(geometry->context->device, &desc, budget, &geometry->fog_depths);
    return status == SULFUR_STATUS_SUCCESS ? sulfur_buffer_write(geometry->fog_depths, 0, depths, desc.size) : status;
}

static sulfur_status graphics_geometry_create(sulfur_graphics_context *context,
    const sulfur_graphics_geometry_description *desc, const sulfur_mesh_asset *mesh,
    struct sulfur_memory_budget *budget,
    sulfur_graphics_geometry **geometry)
{
    if (context == NULL || desc == NULL || geometry == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *geometry = NULL;
    if (context->device == NULL || (mesh == NULL && desc->positions == NULL) ||
        (desc->position_components != 2U && desc->position_components != 3U) ||
        desc->vertex_count == 0U ||
        desc->topology < SULFUR_GRAPHICS_TRIANGLES ||
        desc->topology > SULFUR_GRAPHICS_POINTS ||
        (desc->index_count != 0U && desc->indices == NULL) ||
        context->geometry_count == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t count = desc->index_count != 0U ? desc->index_count : desc->vertex_count;
    if ((desc->topology == SULFUR_GRAPHICS_TRIANGLES && count < 3U) ||
        (desc->topology == SULFUR_GRAPHICS_TRIANGLE_STRIP && count < 3U) ||
        (desc->topology == SULFUR_GRAPHICS_LINES && count < 2U) ||
        (desc->topology == SULFUR_GRAPHICS_LINE_STRIP && count < 2U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    bool has_normals = mesh != NULL ? mesh->normals != NULL : desc->normals != NULL;
    size_t stride = has_normals ? SULFUR_GRAPHICS_VERTEX_STRIDE :
        SULFUR_GRAPHICS_VERTEX_STRIDE_WITHOUT_NORMALS;
    if (desc->vertex_count > SIZE_MAX / stride) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    float *vertices = calloc(desc->vertex_count, stride);
    sulfur_graphics_geometry *created = calloc(1U, sizeof(*created));
    if (vertices == NULL || created == NULL) {
        free(vertices);
        free(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->context = context;
    created->vertex_count = desc->vertex_count;
    created->index_count = desc->index_count;
    created->topology = desc->topology;
    created->has_texcoords = mesh != NULL ? mesh->texcoords != NULL : desc->texcoords != NULL;
    created->has_normals = has_normals;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const float *fog_depths = mesh != NULL ? mesh->fog_depths : desc->fog_depths;
    for (uint32_t i = 0U; i < desc->vertex_count; ++i) {
        float *vertex = vertices + (size_t)i * (stride / sizeof(float));
        sulfur_vec3f position = mesh != NULL ? mesh->positions[i] : (sulfur_vec3f){0};
        const float coordinates[] = {position.x, position.y, position.z};
        for (uint32_t component = 0U; component < desc->position_components; ++component) {
            float value = mesh != NULL ? coordinates[component] :
                desc->positions[(size_t)i * desc->position_components + component];
            if (!isfinite(value)) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            vertex[component] = value;
        }
        for (uint32_t component = 0U; component < 3U; ++component) {
            created->bounds_min[component] = i == 0U ? vertex[component] :
                fminf(created->bounds_min[component], vertex[component]);
            created->bounds_max[component] = i == 0U ? vertex[component] :
                fmaxf(created->bounds_max[component], vertex[component]);
        }
        sulfur_vec4f color = mesh != NULL && mesh->colors != NULL ?
            mesh->colors[i] : (sulfur_vec4f){1, 1, 1, 1};
        const float channels[] = {color.x, color.y, color.z, color.w};
        for (uint32_t component = 0U; component < 4U; ++component) {
            float value = desc->colors != NULL ? desc->colors[(size_t)i * 4U + component] : channels[component];
            if (!isfinite(value) || value < 0.0f || value > 1.0f) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
            vertex[3U + component] = value;
        }
        if (created->has_texcoords) {
            sulfur_vec2f uv = mesh != NULL ? mesh->texcoords[i] : (sulfur_vec2f){0};
            const float components[] = {uv.x, uv.y};
            for (uint32_t component = 0U; component < 2U; ++component) {
                float value = mesh != NULL ? components[component] : desc->texcoords[(size_t)i * 2U + component];
                if (!isfinite(value)) {
                    status = SULFUR_STATUS_INVALID_ARGUMENT;
                    break;
                }
                vertex[7U + component] = value;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && has_normals) {
            sulfur_vec3f input;
            if (mesh != NULL) {
                input = mesh->normals[i];
            } else {
                const float *source = &desc->normals[(size_t)i * 3U];
                input = (sulfur_vec3f){source[0], source[1], source[2]};
            }
            if (mesh != NULL && input.x == 0.f && input.y == 0.f && input.z == 0.f) {
                input.z = 1.f;
            }
            sulfur_vec3d unit;
            status = sulfur_vec3d_normalize((sulfur_vec3d){input.x, input.y, input.z}, &unit);
            if (status == SULFUR_STATUS_SUCCESS) {
                const size_t normal = SULFUR_GRAPHICS_VERTEX_NORMAL_OFFSET / sizeof(float);
                vertex[normal] = (float)unit.x;
                vertex[normal + 1U] = (float)unit.y;
                vertex[normal + 2U] = (float)unit.z;
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
    }
    for (uint32_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < desc->index_count; ++i) {
        if (desc->indices[i] >= desc->vertex_count) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    const sulfur_buffer_description vertex_desc = {
        .size = (uint64_t)desc->vertex_count * stride,
        .usage = SULFUR_BUFFER_VERTEX | (mesh != NULL ? SULFUR_BUFFER_STORAGE : 0U),
        .preference = SULFUR_MEMORY_HOST,
        .required = {.host_visible = true},
        .preferred = {.host_coherent = true},
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_buffer_create_budgeted(context->device, &vertex_desc, budget,
                                                &created->vertices);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_buffer_write(created->vertices, 0U, vertices, vertex_desc.size);
    }
    free(vertices);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = graphics_geometry_upload_fog(created, fog_depths, budget);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = graphics_material_attributes(created, mesh != NULL ? mesh->attribute_sets : desc->attribute_sets,
            mesh != NULL ? mesh->attribute_set_count : desc->attribute_set_count,
            mesh != NULL ? mesh->tangents : desc->tangents, budget);
    }
    if (status == SULFUR_STATUS_SUCCESS && desc->index_count != 0U) {
        const sulfur_buffer_description index_desc = {
            .size = (uint64_t)desc->index_count * sizeof(*desc->indices),
            .usage = SULFUR_BUFFER_INDEX,
            .preference = SULFUR_MEMORY_HOST,
            .required = {.host_visible = true},
            .preferred = {.host_coherent = true},
        };
        status = sulfur_buffer_create_budgeted(context->device, &index_desc, budget,
                                                &created->indices);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_write(created->indices, 0U, desc->indices,
                                         index_desc.size);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_buffer_destroy(created->indices);
        sulfur_buffer_destroy(created->vertices);
        sulfur_buffer_destroy(created->fog_depths);
        sulfur_buffer_destroy(created->material_attributes);
        free(created->uv_sets);
        free(created);
        return status;
    }
    created->revision = ++context->resource_revision;
    ++context->geometry_count;
    *geometry = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_buffer_create(sulfur_graphics_context *context,
    const sulfur_buffer_description *desc, sulfur_buffer **buffer)
{
    if (buffer == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *buffer = NULL;
    if (context == NULL || context->device == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_buffer_create_on_device(context->device, desc, buffer);
}

sulfur_status sulfur_graphics_geometry_create_from_buffers(sulfur_graphics_context *context,
    const sulfur_graphics_geometry_buffers *buffers, sulfur_graphics_geometry **geometry)
{
    if (geometry == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *geometry = NULL;
    if (context == NULL || context->device == NULL || buffers == NULL || buffers->vertices == NULL ||
        context->geometry_count == UINT32_MAX || buffers->vertex_count == 0U ||
        buffers->topology < SULFUR_GRAPHICS_TRIANGLES || buffers->topology > SULFUR_GRAPHICS_POINTS ||
        (buffers->indices == NULL) != (buffers->index_count == 0U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t count = buffers->index_count != 0U ? buffers->index_count : buffers->vertex_count;
    if ((buffers->topology <= SULFUR_GRAPHICS_TRIANGLE_STRIP && count < 3U) ||
        (buffers->topology <= SULFUR_GRAPHICS_LINE_STRIP && count < 2U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_aabbf bounds = buffers->bounds;
    const float minimum[] = {bounds.min.x, bounds.min.y, bounds.min.z};
    const float maximum[] = {bounds.max.x, bounds.max.y, bounds.max.z};
    for (size_t i = 0; i < 3; ++i) {
        if (!isfinite(minimum[i]) || !isfinite(maximum[i]) || minimum[i] > maximum[i]) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    const uint64_t stride = buffers->has_normals ? SULFUR_GRAPHICS_VERTEX_STRIDE :
        SULFUR_GRAPHICS_VERTEX_STRIDE_WITHOUT_NORMALS;
    const struct {
        sulfur_buffer *buffer;
        uint64_t offset, size;
        uint32_t usage;
    } bindings[] = {
        {buffers->vertices, buffers->vertex_offset, buffers->vertex_count * stride, SULFUR_BUFFER_VERTEX},
        {buffers->indices, buffers->index_offset, (uint64_t)buffers->index_count * sizeof(uint32_t), SULFUR_BUFFER_INDEX},
        {buffers->indirect, buffers->indirect_offset, buffers->indices == NULL ? sizeof(VkDrawIndirectCommand)
            : sizeof(VkDrawIndexedIndirectCommand), SULFUR_BUFFER_INDIRECT},
    };
    for (size_t i = 0; i < sizeof bindings / sizeof bindings[0]; ++i) {
        const sulfur_buffer *buffer = bindings[i].buffer;
        if (buffer == NULL) {
            continue;
        }
        if ((buffer->usage & bindings[i].usage) == 0U || bindings[i].offset % sizeof(uint32_t) != 0U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (!sulfur_device_shares_queue(buffer->device, context->device)) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if (!sulfur_buffer_range_valid(buffer->size, bindings[i].offset, bindings[i].size)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    sulfur_graphics_geometry *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (size_t i = 0; i < sizeof bindings / sizeof bindings[0]; ++i) {
        if (bindings[i].buffer == NULL) {
            continue;
        }
        sulfur_status status = sulfur_buffer_retain_graphics(bindings[i].buffer);
        if (status != SULFUR_STATUS_SUCCESS) {
            for (size_t retained = 0; retained < i; ++retained) {
                sulfur_buffer_release_graphics(bindings[retained].buffer);
            }
            free(created);
            return status;
        }
    }
    *created = (sulfur_graphics_geometry){
        .context = context, .vertices = buffers->vertices, .indices = buffers->indices, .indirect = buffers->indirect,
        .vertex_offset = buffers->vertex_offset, .index_offset = buffers->index_offset,
        .indirect_offset = buffers->indirect_offset, .vertex_count = buffers->vertex_count,
        .index_count = buffers->index_count, .topology = buffers->topology, .has_texcoords = buffers->has_texcoords,
        .has_normals = buffers->has_normals, .shared_buffers = true, .revision = ++context->resource_revision,
    };
    memcpy(created->bounds_min, minimum, sizeof minimum);
    memcpy(created->bounds_max, maximum, sizeof maximum);
    ++context->geometry_count;
    *geometry = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_geometry_create_budgeted(sulfur_graphics_context *context,
    const sulfur_graphics_geometry_description *desc, struct sulfur_memory_budget *budget,
    sulfur_graphics_geometry **geometry)
{
    return graphics_geometry_create(context, desc, NULL, budget, geometry);
}

sulfur_status sulfur_graphics_geometry_create_mesh(sulfur_graphics_context *context,
    const sulfur_mesh_asset *mesh, const sulfur_graphics_geometry_buffers *buffers, sulfur_graphics_geometry **geometry)
{
    sulfur_graphics_topology topology = SULFUR_GRAPHICS_POINTS;
    for (uint32_t i = 0U; i < mesh->section_count; ++i) {
        if (mesh->sections[i].topology == SULFUR_MESH_TRIANGLES && mesh->sections[i].index_count >= 3U) {
            topology = SULFUR_GRAPHICS_TRIANGLES;
            break;
        }
    }
    if (buffers != NULL) {
        if (buffers->vertex_count != mesh->vertex_count || buffers->index_count != mesh->index_count ||
            buffers->topology != topology || buffers->has_normals != (mesh->normals != NULL) ||
            buffers->has_texcoords != (mesh->texcoords != NULL) || buffers->indirect != NULL) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        sulfur_graphics_geometry *created = NULL;
        sulfur_status status = sulfur_graphics_geometry_create_from_buffers(context, buffers, &created);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = graphics_geometry_upload_fog(created, mesh->fog_depths, NULL);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = graphics_material_attributes(created, mesh->attribute_sets, mesh->attribute_set_count,
                mesh->tangents, NULL);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            *geometry = created;
        } else if (created != NULL) {
            sulfur_graphics_geometry_release_idle(created);
        }
        return status;
    }
    const sulfur_graphics_geometry_description desc = {
        .position_components = 3U, .vertex_count = mesh->vertex_count,
        .indices = mesh->indices, .index_count = mesh->index_count,
        .topology = topology,
    };
    return graphics_geometry_create(context, &desc, mesh, NULL, geometry);
}

sulfur_status sulfur_graphics_geometry_create(sulfur_graphics_context *context,
                                              const sulfur_graphics_geometry_description *desc,
                                              sulfur_graphics_geometry **geometry)
{
    return sulfur_graphics_geometry_create_budgeted(context, desc, NULL, geometry);
}

sulfur_status sulfur_graphics_geometry_destroy(sulfur_graphics_geometry *geometry)
{
    if (geometry == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (geometry->frame_references != 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_graphics_context *context = geometry->context;
    VkResult result = graphics_wait_for_release(context);
    if (result != VK_SUCCESS) {
        return sulfur_vk_status(result);
    }
    sulfur_graphics_geometry_release_idle(geometry);
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_graphics_geometry_release(sulfur_graphics_geometry *geometry)
{
    if (geometry == NULL) {
        return;
    }
    sulfur_status status = sulfur_graphics_geometry_destroy(geometry);
    if (status == SULFUR_STATUS_RESOURCE_BUSY) {
        geometry->release_pending = true;
    } else if (status == SULFUR_STATUS_DEVICE_LOST) {
        sulfur_graphics_geometry_release_idle(geometry);
    }
}

void sulfur_graphics_geometry_release_idle(sulfur_graphics_geometry *geometry)
{
    if (geometry->shared_buffers) {
        sulfur_buffer_release_graphics(geometry->indirect);
        sulfur_buffer_release_graphics(geometry->indices);
        sulfur_buffer_release_graphics(geometry->vertices);
    } else if (geometry->resident == NULL) {
        sulfur_buffer_destroy(geometry->indices);
        sulfur_buffer_destroy(geometry->vertices);
    }
    if (geometry->resident != NULL) {
        sulfur_cache_release(geometry->resident);
    } else {
        sulfur_buffer_destroy(geometry->fog_depths);
        sulfur_buffer_destroy(geometry->material_attributes);
        free(geometry->uv_sets);
    }
    --geometry->context->geometry_count;
    free(geometry);
}

sulfur_status sulfur_graphics_geometry_get_native(
    const sulfur_graphics_geometry *geometry,
    sulfur_graphics_native_geometry *native)
{
    if (geometry == NULL || native == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (geometry->vertex_offset != 0U || geometry->index_offset != 0U || geometry->indirect != NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const VkPrimitiveTopology topologies[5] = {
        VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
        VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
        VK_PRIMITIVE_TOPOLOGY_LINE_LIST,
        VK_PRIMITIVE_TOPOLOGY_LINE_STRIP,
        VK_PRIMITIVE_TOPOLOGY_POINT_LIST,
    };
    *native = (sulfur_graphics_native_geometry){
        .vertices = geometry->vertices->handle,
        .indices = geometry->indices != NULL ? geometry->indices->handle : VK_NULL_HANDLE,
        .vertex_count = geometry->vertex_count,
        .index_count = geometry->index_count,
        .topology = topologies[geometry->topology],
        .index_type = VK_INDEX_TYPE_UINT32,
        .vertex_stride = geometry->has_normals ? SULFUR_GRAPHICS_VERTEX_STRIDE :
            SULFUR_GRAPHICS_VERTEX_STRIDE_WITHOUT_NORMALS,
        .has_normals = geometry->has_normals,
    };
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_polygon_triangulate(
    const sulfur_graphics_polygon_description *desc, uint32_t **indices, uint32_t *index_count)
{
    if (indices == NULL || index_count == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (desc == NULL || (desc->generate_texcoords && desc->texcoords != NULL)) {
        *indices = NULL;
        *index_count = 0U;
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_polygon_description polygon = {
        desc->positions, desc->contour_vertex_counts, desc->contour_count,
    };
    return sulfur_polygon_triangulate_f32(&polygon, indices, index_count);
}

sulfur_status sulfur_graphics_polygon_create(sulfur_graphics_context *context,
                                             const sulfur_graphics_polygon_description *desc,
                                             sulfur_graphics_geometry **geometry)
{
    if (geometry == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *geometry = NULL;
    if (context == NULL || desc == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t *indices = NULL;
    uint32_t index_count = 0U;
    sulfur_status status = sulfur_graphics_polygon_triangulate(desc, &indices, &index_count);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    uint32_t vertex_count = 0U;
    for (uint32_t i = 0U; i < desc->contour_count; ++i) {
        vertex_count += desc->contour_vertex_counts[i];
    }
    float *generated = NULL;
    if (desc->generate_texcoords) {
        generated = calloc((size_t)vertex_count * 2U, sizeof(*generated));
        if (generated == NULL) {
            free(indices);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        float min_x = desc->positions[0];
        float max_x = min_x;
        float min_y = desc->positions[1];
        float max_y = min_y;
        for (uint32_t i = 1U; i < vertex_count; ++i) {
            min_x = fminf(min_x, desc->positions[(size_t)i * 2U]);
            max_x = fmaxf(max_x, desc->positions[(size_t)i * 2U]);
            min_y = fminf(min_y, desc->positions[(size_t)i * 2U + 1U]);
            max_y = fmaxf(max_y, desc->positions[(size_t)i * 2U + 1U]);
        }
        float width = max_x - min_x;
        float height = max_y - min_y;
        if (!isfinite(width) || !isfinite(height) || width <= 0.0f || height <= 0.0f) {
            free(generated);
            free(indices);
            return SULFUR_STATUS_INVALID_RANGE;
        }
        for (uint32_t i = 0U; i < vertex_count; ++i) {
            generated[(size_t)i * 2U] =
                (desc->positions[(size_t)i * 2U] - min_x) / width;
            generated[(size_t)i * 2U + 1U] =
                (desc->positions[(size_t)i * 2U + 1U] - min_y) / height;
        }
    }
    const sulfur_graphics_geometry_description geometry_desc = {
        .positions = desc->positions,
        .position_components = 2U,
        .vertex_count = vertex_count,
        .colors = desc->colors,
        .texcoords = generated != NULL ? generated : desc->texcoords,
        .indices = indices,
        .index_count = index_count,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    status = sulfur_graphics_geometry_create(context, &geometry_desc, geometry);
    free(generated);
    free(indices);
    return status;
}

typedef struct sprite_point {
    uint32_t x;
    uint32_t y;
} sprite_point;

typedef struct sprite_contour {
    uint32_t offset;
    uint32_t count;
    double area;
} sprite_contour;

typedef struct sprite_segment {
    uint32_t first;
    uint32_t last;
} sprite_segment;

static bool sprite_mask_at(const uint8_t *mask, uint32_t width, uint32_t height,
                           int64_t x, int64_t y)
{
    return x >= 0 && y >= 0 && x < width && y < height &&
           mask[(size_t)y * width + (size_t)x] != 0U;
}

static bool sprite_boundary_edge(const uint8_t *mask, uint32_t width,
                                 uint32_t height, uint32_t x, uint32_t y,
                                 uint32_t direction, size_t *edge)
{
    int64_t cell_x = x;
    int64_t cell_y = y;
    int64_t neighbor_x = x;
    int64_t neighbor_y = y;
    if (direction == 0U) {
        neighbor_y -= 1;
    } else if (direction == 1U) {
        cell_x -= 1;
    } else if (direction == 2U) {
        cell_x -= 1;
        cell_y -= 1;
        neighbor_x -= 1;
    } else {
        cell_y -= 1;
        neighbor_x -= 1;
        neighbor_y -= 1;
    }
    if (!sprite_mask_at(mask, width, height, cell_x, cell_y) ||
        sprite_mask_at(mask, width, height, neighbor_x, neighbor_y)) {
        return false;
    }
    *edge = ((size_t)cell_y * width + (size_t)cell_x) * 4U + direction;
    return true;
}

static sulfur_status sprite_append_point(sprite_point **points, uint32_t *count,
                                         uint32_t *capacity, sprite_point point)
{
    if (*count == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (*count == *capacity) {
        uint32_t grown = *capacity < 64U ? 64U :
                         *capacity > UINT32_MAX / 2U ? UINT32_MAX : *capacity * 2U;
        size_t bytes = (size_t)grown * sizeof(**points);
        if (bytes / sizeof(**points) != grown) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        sprite_point *resized = realloc(*points, bytes);
        if (resized == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        *points = resized;
        *capacity = grown;
    }
    (*points)[(*count)++] = point;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status sprite_append_contour(sprite_contour **contours,
                                           uint32_t *count, uint32_t *capacity,
                                           sprite_contour contour)
{
    if (*count == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (*count == *capacity) {
        uint32_t grown = *capacity < 16U ? 16U :
                         *capacity > UINT32_MAX / 2U ? UINT32_MAX : *capacity * 2U;
        size_t bytes = (size_t)grown * sizeof(**contours);
        if (bytes / sizeof(**contours) != grown) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        sprite_contour *resized = realloc(*contours, bytes);
        if (resized == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        *contours = resized;
        *capacity = grown;
    }
    (*contours)[(*count)++] = contour;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status sprite_trace_contours(const uint8_t *mask, uint32_t width,
                                           uint32_t height, sprite_point **points,
                                           uint32_t *point_count,
                                           sprite_contour **contours,
                                           uint32_t *contour_count)
{
    size_t pixel_count = (size_t)width * height;
    uint8_t *visited = calloc(pixel_count, 4U);
    if (visited == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    uint32_t point_capacity = 0U;
    uint32_t contour_capacity = 0U;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t y = 0U; y < height && status == SULFUR_STATUS_SUCCESS; ++y) {
        for (uint32_t x = 0U; x < width && status == SULFUR_STATUS_SUCCESS; ++x) {
            if (mask[(size_t)y * width + x] == 0U) {
                continue;
            }
            for (uint32_t side = 0U; side < 4U && status == SULFUR_STATUS_SUCCESS; ++side) {
                uint32_t start_x = x + (side == 1U || side == 2U ? 1U : 0U);
                uint32_t start_y = y + (side >= 2U ? 1U : 0U);
                size_t first_edge = 0U;
                if (!sprite_boundary_edge(mask, width, height, start_x,
                                          start_y, side, &first_edge) ||
                    visited[first_edge] != 0U) {
                    continue;
                }
                uint32_t first_point = *point_count;
                uint32_t vertex_x = start_x;
                uint32_t vertex_y = start_y;
                uint32_t direction = side;
                size_t edge = first_edge;
                while (status == SULFUR_STATUS_SUCCESS) {
                    visited[edge] = 1U;
                    status = sprite_append_point(points, point_count,
                                                 &point_capacity,
                                                 (sprite_point){vertex_x, vertex_y});
                    if (status != SULFUR_STATUS_SUCCESS) {
                        break;
                    }
                    if (direction == 0U) {
                        ++vertex_x;
                    } else if (direction == 1U) {
                        ++vertex_y;
                    } else if (direction == 2U) {
                        --vertex_x;
                    } else {
                        --vertex_y;
                    }
                    bool found = false;
                    for (uint32_t turn = 0U; turn < 4U; ++turn) {
                        uint32_t candidate = (direction + 1U + 4U - turn) % 4U;
                        size_t next_edge = 0U;
                        if (sprite_boundary_edge(mask, width, height, vertex_x,
                                                 vertex_y, candidate, &next_edge) &&
                            (visited[next_edge] == 0U || next_edge == first_edge)) {
                            direction = candidate;
                            edge = next_edge;
                            found = true;
                            break;
                        }
                    }
                    if (!found || *point_count - first_point > pixel_count * 4U) {
                        status = SULFUR_STATUS_UNSUPPORTED;
                        break;
                    }
                    if (edge == first_edge) {
                        break;
                    }
                }
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sprite_append_contour(contours, contour_count,
                        &contour_capacity,
                        (sprite_contour){.offset = first_point,
                                         .count = *point_count - first_point});
                }
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && *point_count != 0U) {
        sprite_point *scratch = malloc((size_t)*point_count * sizeof(*scratch));
        if (scratch == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        } else {
            for (uint32_t contour = 0U; contour < *contour_count &&
                 status == SULFUR_STATUS_SUCCESS; ++contour) {
                bool split = true;
                while (split && status == SULFUR_STATUS_SUCCESS) {
                    split = false;
                    sprite_contour *current = &(*contours)[contour];
                    for (uint32_t first = 0U; first < current->count && !split; ++first) {
                        for (uint32_t second = first + 1U;
                             second < current->count; ++second) {
                            sprite_point a = (*points)[current->offset + first];
                            sprite_point b = (*points)[current->offset + second];
                            if (a.x != b.x || a.y != b.y) {
                                continue;
                            }
                            uint32_t part_count = second - first;
                            uint32_t remainder = current->count - part_count;
                            if (part_count < 4U || remainder < 4U) {
                                status = SULFUR_STATUS_UNSUPPORTED;
                                break;
                            }
                            for (uint32_t i = 0U; i < current->count; ++i) {
                                scratch[i] = (*points)[current->offset +
                                    (first + i) % current->count];
                            }
                            memcpy(*points + current->offset, scratch,
                                   (size_t)current->count * sizeof(*scratch));
                            sprite_contour remainder_contour = {
                                .offset = current->offset + part_count,
                                .count = remainder,
                            };
                            current->count = part_count;
                            status = sprite_append_contour(contours, contour_count,
                                &contour_capacity, remainder_contour);
                            split = true;
                            break;
                        }
                    }
                }
            }
            free(scratch);
        }
    }
    free(visited);
    return status;
}

static sulfur_status sprite_make_mask(uint32_t width, uint32_t height,
                                      const uint8_t *rgba,
                                      const sulfur_graphics_sprite_settings *settings,
                                      uint8_t **mask)
{
    size_t pixel_count = (size_t)width * height;
    uint8_t *created = calloc(pixel_count, 1U);
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (settings->edge_padding == 0.0f) {
        for (size_t i = 0U; i < pixel_count; ++i) {
            created[i] = rgba[i * 4U + 3U] > settings->alpha_threshold;
        }
        *mask = created;
        return SULFUR_STATUS_SUCCESS;
    }
    double *horizontal = malloc(pixel_count * sizeof(*horizontal));
    uint32_t *sites = malloc((size_t)height * sizeof(*sites));
    double *breaks = malloc(((size_t)height + 1U) * sizeof(*breaks));
    if (horizontal == NULL || sites == NULL || breaks == NULL) {
        free(horizontal);
        free(sites);
        free(breaks);
        free(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const double distant = 1.0e30;
    for (uint32_t y = 0U; y < height; ++y) {
        int64_t nearest = -1;
        for (uint32_t x = 0U; x < width; ++x) {
            size_t pixel = (size_t)y * width + x;
            if (rgba[pixel * 4U + 3U] > settings->alpha_threshold) {
                nearest = x;
            }
            double distance = nearest < 0 ? distant : (double)x - nearest;
            horizontal[pixel] = nearest < 0 ? distant : distance * distance;
        }
        nearest = -1;
        for (uint32_t x = width; x-- > 0U;) {
            size_t pixel = (size_t)y * width + x;
            if (rgba[pixel * 4U + 3U] > settings->alpha_threshold) {
                nearest = x;
            }
            if (nearest >= 0) {
                double distance = (double)nearest - x;
                horizontal[pixel] = fmin(horizontal[pixel], distance * distance);
            }
        }
    }
    double reach = (double)settings->edge_padding + 0.5;
    double reach_squared = reach * reach;
    for (uint32_t x = 0U; x < width; ++x) {
        int64_t last = -1;
        for (uint32_t y = 0U; y < height; ++y) {
            double value = horizontal[(size_t)y * width + x];
            if (value == distant) {
                continue;
            }
            double position = (double)y;
            double intercept = value + position * position;
            double split = -INFINITY;
            while (last >= 0) {
                double old_position = sites[last];
                double old_value = horizontal[(size_t)sites[last] * width + x];
                split = (intercept - old_value - old_position * old_position) /
                        (2.0 * (position - old_position));
                if (split > breaks[last]) {
                    break;
                }
                --last;
            }
            sites[++last] = y;
            breaks[last] = last == 0 ? -INFINITY : split;
        }
        if (last < 0) {
            continue;
        }
        uint32_t site = 0U;
        for (uint32_t y = 0U; y < height; ++y) {
            while ((int64_t)site < last && breaks[site + 1U] < y) {
                ++site;
            }
            double dy = (double)y - sites[site];
            created[(size_t)y * width + x] =
                horizontal[(size_t)sites[site] * width + x] + dy * dy <= reach_squared;
        }
    }
    free(horizontal);
    free(sites);
    free(breaks);
    *mask = created;
    return SULFUR_STATUS_SUCCESS;
}

static double sprite_segment_distance_squared(sprite_point point,
                                               sprite_point first,
                                               sprite_point last)
{
    double dx = (double)last.x - first.x;
    double dy = (double)last.y - first.y;
    double px = (double)point.x - first.x;
    double py = (double)point.y - first.y;
    double length_squared = dx * dx + dy * dy;
    double fraction = length_squared == 0.0 ? 0.0 :
                      fmax(0.0, fmin(1.0, (px * dx + py * dy) / length_squared));
    double error_x = px - fraction * dx;
    double error_y = py - fraction * dy;
    return error_x * error_x + error_y * error_y;
}

static sulfur_status sprite_simplify_contour(const sprite_point *points,
                                             uint32_t count, double error,
                                             uint8_t *keep)
{
    if (count < 4U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sprite_segment *segments = malloc((size_t)count * sizeof(*segments));
    if (segments == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    uint32_t opposite = 1U;
    double farthest = 0.0;
    for (uint32_t i = 1U; i < count; ++i) {
        double dx = (double)points[i].x - points[0].x;
        double dy = (double)points[i].y - points[0].y;
        double distance = dx * dx + dy * dy;
        if (distance > farthest) {
            farthest = distance;
            opposite = i;
        }
    }
    keep[0] = 1U;
    keep[opposite] = 1U;
    uint32_t pending = 0U;
    segments[pending++] = (sprite_segment){0U, opposite};
    segments[pending++] = (sprite_segment){opposite, count};
    double error_squared = error * error;
    while (pending != 0U) {
        sprite_segment segment = segments[--pending];
        uint32_t selected = UINT32_MAX;
        double largest = error_squared;
        for (uint32_t i = segment.first + 1U; i < segment.last; ++i) {
            double distance = sprite_segment_distance_squared(points[i % count],
                points[segment.first % count], points[segment.last % count]);
            if (distance > largest) {
                largest = distance;
                selected = i;
            }
        }
        if (selected != UINT32_MAX) {
            keep[selected % count] = 1U;
            segments[pending++] = (sprite_segment){segment.first, selected};
            segments[pending++] = (sprite_segment){selected, segment.last};
        }
    }
    uint32_t kept = 0U;
    for (uint32_t i = 0U; i < count; ++i) {
        kept += keep[i] != 0U;
    }
    if (kept == 2U) {
        uint32_t selected = UINT32_MAX;
        double largest = 0.0;
        for (uint32_t i = 1U; i < count; ++i) {
            if (keep[i] != 0U) {
                continue;
            }
            double distance = sprite_segment_distance_squared(points[i],
                                                               points[0],
                                                               points[opposite]);
            if (distance > largest) {
                largest = distance;
                selected = i;
            }
        }
        if (selected != UINT32_MAX) {
            keep[selected] = 1U;
        }
    }
    free(segments);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status sprite_simplify(const sprite_point *points,
                                     const sprite_contour *raw_contours,
                                     uint32_t contour_count, uint32_t raw_count,
                                     double error, float **positions,
                                     sprite_contour **contours,
                                     uint32_t *vertex_count)
{
    size_t position_bytes = (size_t)raw_count * 2U * sizeof(float);
    if (position_bytes / (2U * sizeof(float)) != raw_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    float *created_positions = malloc(position_bytes);
    sprite_contour *created_contours = calloc(contour_count, sizeof(*created_contours));
    uint8_t *keep = calloc(raw_count, 1U);
    if (created_positions == NULL || created_contours == NULL || keep == NULL) {
        free(created_positions);
        free(created_contours);
        free(keep);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    uint32_t written = 0U;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t contour = 0U; contour < contour_count; ++contour) {
        const sprite_contour *raw = &raw_contours[contour];
        memset(keep, 0, raw->count);
        status = sprite_simplify_contour(points + raw->offset, raw->count,
                                         error, keep);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        created_contours[contour].offset = written;
        for (uint32_t i = 0U; i < raw->count; ++i) {
            if (keep[i] != 0U) {
                sprite_point point = points[raw->offset + i];
                created_positions[(size_t)written * 2U] = (float)point.x;
                created_positions[(size_t)written * 2U + 1U] = (float)point.y;
                ++written;
            }
        }
        created_contours[contour].count = written - created_contours[contour].offset;
        uint32_t start = created_contours[contour].offset;
        uint32_t count = created_contours[contour].count;
        bool removed = true;
        while (removed && count > 3U) {
            removed = false;
            for (uint32_t i = 0U; i < count; ++i) {
                uint32_t previous = start + (i + count - 1U) % count;
                uint32_t current = start + i;
                uint32_t next = start + (i + 1U) % count;
                const float *point = created_positions + (size_t)current * 2U;
                const float *start = created_positions + (size_t)previous * 2U;
                const float *end = created_positions + (size_t)next * 2U;
                if (sulfur_point_on_segment_f32((sulfur_vec2f){point[0], point[1]},
                        (sulfur_vec2f){start[0], start[1]}, (sulfur_vec2f){end[0], end[1]})) {
                    memmove(created_positions + (size_t)current * 2U,
                            created_positions + (size_t)(current + 1U) * 2U,
                            (size_t)(written - current - 1U) * 2U * sizeof(float));
                    --written;
                    --count;
                    removed = true;
                    break;
                }
            }
        }
        created_contours[contour].count = count;
        if (created_contours[contour].count < 3U) {
            status = SULFUR_STATUS_UNSUPPORTED;
            break;
        }
        double area = 0.0;
        for (uint32_t i = 0U; i < count; ++i) {
            uint32_t a = start + i;
            uint32_t b = start + (i + 1U) % count;
            area += (double)created_positions[(size_t)a * 2U] *
                    created_positions[(size_t)b * 2U + 1U] -
                    (double)created_positions[(size_t)b * 2U] *
                    created_positions[(size_t)a * 2U + 1U];
        }
        if (area == 0.0) {
            status = SULFUR_STATUS_UNSUPPORTED;
            break;
        }
        created_contours[contour].area = area;
    }
    free(keep);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created_positions);
        free(created_contours);
        return status;
    }
    *positions = created_positions;
    *contours = created_contours;
    *vertex_count = written;
    return SULFUR_STATUS_SUCCESS;
}

static bool sprite_contour_contains(const float *positions,
                                    sprite_contour contour, double x, double y)
{
    bool inside = false;
    for (uint32_t i = 0U, previous = contour.count - 1U;
         i < contour.count; previous = i++) {
        uint32_t a = contour.offset + i;
        uint32_t b = contour.offset + previous;
        double ax = positions[(size_t)a * 2U];
        double ay = positions[(size_t)a * 2U + 1U];
        double bx = positions[(size_t)b * 2U];
        double by = positions[(size_t)b * 2U + 1U];
        if ((ay > y) != (by > y) &&
            x < ax + (y - ay) * (bx - ax) / (by - ay)) {
            inside = !inside;
        }
    }
    return inside;
}

static sulfur_status sprite_triangulate_contours(
    uint32_t width, uint32_t height, const float *positions,
    const sprite_contour *contours, uint32_t contour_count,
    uint32_t vertex_count, struct sulfur_graphics_sprite_mesh *mesh)
{
    uint32_t *parents = malloc((size_t)contour_count * sizeof(*parents));
    uint32_t *component_counts = malloc((size_t)contour_count * sizeof(*component_counts));
    float *component_positions = malloc((size_t)vertex_count * 2U * sizeof(float));
    uint64_t index_capacity = 3U * ((uint64_t)vertex_count + 2U * contour_count);
    if (index_capacity > SIZE_MAX / sizeof(uint32_t) ||
        index_capacity > UINT32_MAX) {
        free(parents);
        free(component_counts);
        free(component_positions);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    mesh->positions = malloc((size_t)vertex_count * 2U * sizeof(float));
    mesh->texcoords = malloc((size_t)vertex_count * 2U * sizeof(float));
    mesh->indices = malloc((size_t)index_capacity * sizeof(uint32_t));
    if (parents == NULL || component_counts == NULL || component_positions == NULL ||
        mesh->positions == NULL || mesh->texcoords == NULL || mesh->indices == NULL) {
        free(parents);
        free(component_counts);
        free(component_positions);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0U; i < contour_count; ++i) {
        parents[i] = UINT32_MAX;
        if (contours[i].area >= 0.0) {
            continue;
        }
        double x = positions[(size_t)contours[i].offset * 2U];
        double y = positions[(size_t)contours[i].offset * 2U + 1U];
        double smallest = INFINITY;
        for (uint32_t j = 0U; j < contour_count; ++j) {
            if (contours[j].area > 0.0 &&
                fabs(contours[j].area) < smallest &&
                sprite_contour_contains(positions, contours[j], x, y)) {
                smallest = fabs(contours[j].area);
                parents[i] = j;
            }
        }
        if (parents[i] == UINT32_MAX) {
            status = SULFUR_STATUS_UNSUPPORTED;
            goto cleanup;
        }
    }
    for (uint32_t outer = 0U; outer < contour_count; ++outer) {
        if (contours[outer].area <= 0.0) {
            continue;
        }
        uint32_t base = mesh->vertex_count;
        uint32_t component_vertices = 0U;
        uint32_t component_contours = 0U;
        for (uint32_t selection = 0U; selection <= contour_count; ++selection) {
            uint32_t contour = selection == 0U ? outer : selection - 1U;
            if (contour == outer && selection != 0U) {
                continue;
            }
            if (selection != 0U && parents[contour] != outer) {
                continue;
            }
            const sprite_contour selected = contours[contour];
            memcpy(component_positions + (size_t)component_vertices * 2U,
                   positions + (size_t)selected.offset * 2U,
                   (size_t)selected.count * 2U * sizeof(float));
            component_counts[component_contours++] = selected.count;
            for (uint32_t i = 0U; i < selected.count; ++i) {
                float x = positions[(size_t)(selected.offset + i) * 2U];
                float y = positions[(size_t)(selected.offset + i) * 2U + 1U];
                mesh->positions[(size_t)(base + component_vertices + i) * 2U] = x;
                mesh->positions[(size_t)(base + component_vertices + i) * 2U + 1U] = y;
                mesh->texcoords[(size_t)(base + component_vertices + i) * 2U] =
                    x / (float)width;
                mesh->texcoords[(size_t)(base + component_vertices + i) * 2U + 1U] =
                    y / (float)height;
            }
            component_vertices += selected.count;
        }
        const sulfur_graphics_polygon_description desc = {
            .positions = component_positions,
            .contour_vertex_counts = component_counts,
            .contour_count = component_contours,
        };
        uint32_t *component_indices = NULL;
        uint32_t component_index_count = 0U;
        status = sulfur_graphics_polygon_triangulate(&desc, &component_indices,
                                                      &component_index_count);
        if (status != SULFUR_STATUS_SUCCESS) {
            free(component_indices);
            goto cleanup;
        }
        for (uint32_t i = 0U; i < component_index_count; ++i) {
            mesh->indices[mesh->index_count + i] = base + component_indices[i];
        }
        mesh->index_count += component_index_count;
        mesh->vertex_count += component_vertices;
        free(component_indices);
    }
    if (mesh->vertex_count != vertex_count) {
        status = SULFUR_STATUS_UNSUPPORTED;
    }

cleanup:
    free(parents);
    free(component_counts);
    free(component_positions);
    return status;
}

void sulfur_graphics_sprite_mesh_free(struct sulfur_graphics_sprite_mesh *mesh)
{
    if (mesh != NULL) {
        free(mesh->positions);
        free(mesh->texcoords);
        free(mesh->indices);
        *mesh = (struct sulfur_graphics_sprite_mesh){0};
    }
}

static sulfur_status sprite_build_runs(const uint8_t *mask, uint32_t width,
                                       uint32_t height, uint32_t max_vertices,
                                       uint32_t *required_vertices,
                                       struct sulfur_graphics_sprite_mesh *mesh)
{
    uint64_t run_count = 0U;
    for (uint32_t y = 0U; y < height; ++y) {
        bool active = false;
        for (uint32_t x = 0U; x < width; ++x) {
            bool visible = mask[(size_t)y * width + x] != 0U;
            if (visible && !active) {
                ++run_count;
            }
            active = visible;
        }
    }
    if (run_count > UINT32_MAX / 6U ||
        run_count > SIZE_MAX / (8U * sizeof(float))) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *required_vertices = (uint32_t)(run_count * 4U);
    if (*required_vertices > max_vertices) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    mesh->positions = malloc((size_t)run_count * 8U * sizeof(float));
    mesh->texcoords = malloc((size_t)run_count * 8U * sizeof(float));
    mesh->indices = malloc((size_t)run_count * 6U * sizeof(uint32_t));
    if (mesh->positions == NULL || mesh->texcoords == NULL || mesh->indices == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t y = 0U; y < height; ++y) {
        uint32_t x = 0U;
        while (x < width) {
            if (mask[(size_t)y * width + x] == 0U) {
                ++x;
                continue;
            }
            uint32_t left = x;
            while (x < width && mask[(size_t)y * width + x] != 0U) {
                ++x;
            }
            float corners[] = {(float)left, (float)y, (float)x, (float)y,
                               (float)x, (float)(y + 1U),
                               (float)left, (float)(y + 1U)};
            uint32_t base = mesh->vertex_count;
            for (uint32_t corner = 0U; corner < 4U; ++corner) {
                float px = corners[(size_t)corner * 2U];
                float py = corners[(size_t)corner * 2U + 1U];
                mesh->positions[(size_t)(base + corner) * 2U] = px;
                mesh->positions[(size_t)(base + corner) * 2U + 1U] = py;
                mesh->texcoords[(size_t)(base + corner) * 2U] = px / width;
                mesh->texcoords[(size_t)(base + corner) * 2U + 1U] = py / height;
            }
            const uint32_t quad[] = {0U, 1U, 2U, 0U, 2U, 3U};
            for (uint32_t i = 0U; i < 6U; ++i) {
                mesh->indices[mesh->index_count + i] = base + quad[i];
            }
            mesh->vertex_count += 4U;
            mesh->index_count += 6U;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_sprite_mesh_build(
    uint32_t width, uint32_t height, const uint8_t *rgba,
    const sulfur_graphics_sprite_settings *settings,
    uint32_t *required_vertices, struct sulfur_graphics_sprite_mesh *mesh)
{
    if (mesh == NULL || required_vertices == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *mesh = (struct sulfur_graphics_sprite_mesh){0};
    *required_vertices = 0U;
    if (rgba == NULL || settings == NULL || width == 0U || height == 0U ||
        settings->max_vertices < 3U || !isfinite(settings->max_error) ||
        settings->max_error < 0.0f || !isfinite(settings->edge_padding) ||
        settings->edge_padding < 0.0f ||
        (uint64_t)width * height > UINT32_MAX / 4U ||
        (uint64_t)width * height > SIZE_MAX / (4U * sizeof(double))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint8_t *mask = NULL;
    sulfur_status status = sprite_make_mask(width, height, rgba, settings, &mask);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sprite_point *points = NULL;
    sprite_contour *raw_contours = NULL;
    uint32_t point_count = 0U;
    uint32_t contour_count = 0U;
    status = sprite_trace_contours(mask, width, height, &points, &point_count,
                                   &raw_contours, &contour_count);
    if (status != SULFUR_STATUS_SUCCESS || contour_count == 0U) {
        free(mask);
        free(points);
        free(raw_contours);
        return status;
    }
    double error = settings->max_error;
    for (;;) {
        float *positions = NULL;
        sprite_contour *contours = NULL;
        uint32_t vertex_count = 0U;
        status = sprite_simplify(points, raw_contours, contour_count,
                                 point_count, error, &positions,
                                 &contours, &vertex_count);
        if (status == SULFUR_STATUS_SUCCESS) {
            *required_vertices = vertex_count;
            status = sprite_triangulate_contours(width, height, positions,
                contours, contour_count, vertex_count, mesh);
            if (status == SULFUR_STATUS_SUCCESS &&
                vertex_count > settings->max_vertices) {
                status = SULFUR_STATUS_INVALID_RANGE;
            }
        }
        free(positions);
        free(contours);
        if (status == SULFUR_STATUS_SUCCESS ||
            status == SULFUR_STATUS_INVALID_RANGE ||
            status == SULFUR_STATUS_ALLOCATION_FAILED || error == 0.0) {
            break;
        }
        sulfur_graphics_sprite_mesh_free(mesh);
        error = error < 0.02 ? 0.0 : error * 0.5;
    }
    if (status == SULFUR_STATUS_INVALID_ARGUMENT ||
        status == SULFUR_STATUS_UNSUPPORTED) {
        sulfur_graphics_sprite_mesh_free(mesh);
        status = sprite_build_runs(mask, width, height, settings->max_vertices,
                                   required_vertices, mesh);
    }
    free(mask);
    free(points);
    free(raw_contours);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_sprite_mesh_free(mesh);
    }
    return status;
}

sulfur_status sulfur_graphics_sprite_geometry_create(
    sulfur_graphics_context *context, uint32_t width, uint32_t height,
    const uint8_t *rgba, const sulfur_graphics_sprite_settings *settings,
    uint32_t *required_vertices, sulfur_graphics_sprite_geometry **sprite)
{
    if (sprite == NULL || required_vertices == NULL || context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *sprite = NULL;
    *required_vertices = 0U;
    sulfur_graphics_sprite_geometry *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->context = context;
    sulfur_status status = sulfur_graphics_sprite_geometry_update(created,
        width, height, rgba, settings, required_vertices, NULL);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        return status;
    }
    *sprite = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_sprite_geometry_update(
    sulfur_graphics_sprite_geometry *sprite, uint32_t width, uint32_t height,
    const uint8_t *rgba, const sulfur_graphics_sprite_settings *settings,
    uint32_t *required_vertices, bool *regenerated)
{
    if (sprite == NULL || required_vertices == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *required_vertices = 0U;
    if (regenerated != NULL) {
        *regenerated = false;
    }
    if (rgba == NULL || settings == NULL || width == 0U || height == 0U ||
        (uint64_t)width * height > SIZE_MAX / 4U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t image_bytes = (size_t)width * height * 4U;
    if (sprite->rgba != NULL && sprite->width == width && sprite->height == height &&
        sprite->settings.alpha_threshold == settings->alpha_threshold &&
        sprite->settings.max_error == settings->max_error &&
        sprite->settings.max_vertices == settings->max_vertices &&
        sprite->settings.edge_padding == settings->edge_padding &&
        memcmp(sprite->rgba, rgba, image_bytes) == 0) {
        *required_vertices = sprite->mesh.vertex_count;
        return SULFUR_STATUS_SUCCESS;
    }
    struct sulfur_graphics_sprite_mesh replacement = {0};
    sulfur_status status = sulfur_graphics_sprite_mesh_build(width, height, rgba,
        settings, required_vertices, &replacement);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    uint8_t *image_copy = malloc(image_bytes);
    if (image_copy == NULL) {
        sulfur_graphics_sprite_mesh_free(&replacement);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(image_copy, rgba, image_bytes);
    sulfur_graphics_geometry *new_geometry = NULL;
    if (replacement.vertex_count != 0U) {
        const sulfur_graphics_geometry_description geometry_desc = {
            .positions = replacement.positions,
            .position_components = 2U,
            .vertex_count = replacement.vertex_count,
            .texcoords = replacement.texcoords,
            .indices = replacement.indices,
            .index_count = replacement.index_count,
            .topology = SULFUR_GRAPHICS_TRIANGLES,
        };
        status = sulfur_graphics_geometry_create(sprite->context, &geometry_desc,
                                                 &new_geometry);
    }
    if (status == SULFUR_STATUS_SUCCESS && sprite->geometry != NULL) {
        status = sulfur_graphics_geometry_destroy(sprite->geometry);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        if (new_geometry != NULL) {
            (void)sulfur_graphics_geometry_destroy(new_geometry);
        }
        sulfur_graphics_sprite_mesh_free(&replacement);
        free(image_copy);
        return status;
    }
    sulfur_graphics_sprite_mesh_free(&sprite->mesh);
    free(sprite->rgba);
    sprite->mesh = replacement;
    sprite->geometry = new_geometry;
    sprite->rgba = image_copy;
    sprite->width = width;
    sprite->height = height;
    sprite->settings = *settings;
    if (regenerated != NULL) {
        *regenerated = true;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_sprite_geometry_create_from_image(sulfur_graphics_context *context,
    const sulfur_image *image, const sulfur_graphics_sprite_settings *settings,
    uint32_t *required_vertices, sulfur_graphics_sprite_geometry **sprite)
{
    sulfur_image_information info;
    const uint8_t *pixels;
    sulfur_status status = sulfur_image_get_information(image, &info);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_image_get_pixels(image, &pixels);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    return sulfur_graphics_sprite_geometry_create(context, info.width, info.height, pixels,
        settings, required_vertices, sprite);
}

sulfur_status sulfur_graphics_sprite_geometry_get_mesh(
    const sulfur_graphics_sprite_geometry *sprite,
    sulfur_graphics_sprite_mesh_view *view)
{
    if (sprite == NULL || view == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *view = (sulfur_graphics_sprite_mesh_view){
        .positions = sprite->mesh.positions,
        .indices = sprite->mesh.indices,
        .vertex_count = sprite->mesh.vertex_count,
        .index_count = sprite->mesh.index_count,
    };
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_sprite_geometry_get_geometry(
    sulfur_graphics_sprite_geometry *sprite,
    sulfur_graphics_geometry **borrowed_geometry)
{
    if (sprite == NULL || borrowed_geometry == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *borrowed_geometry = sprite->geometry;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_sprite_geometry_destroy(
    sulfur_graphics_sprite_geometry *sprite)
{
    if (sprite == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sprite->geometry != NULL) {
        sulfur_status status = sulfur_graphics_geometry_destroy(sprite->geometry);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    sulfur_graphics_sprite_mesh_free(&sprite->mesh);
    free(sprite->rgba);
    free(sprite);
    return SULFUR_STATUS_SUCCESS;
}

void graphics_texture_invalidate(sulfur_graphics_texture *texture)
{
    while (texture->watchers != NULL) {
        struct sulfur_graphics_texture_watcher *watcher = texture->watchers;
        watcher->invalidate(watcher->owner);
    }
}

static void graphics_texture_cleanup(sulfur_graphics_texture *texture)
{
    graphics_texture_invalidate(texture);
    VkDevice device = texture->context->device->logical;
    if (texture->upload_fence != VK_NULL_HANDLE) {
        vkDestroyFence(device, texture->upload_fence, NULL);
    }
    if (texture->upload_pool != VK_NULL_HANDLE) {
        vkDestroyCommandPool(device, texture->upload_pool, NULL);
    }
    if (texture->descriptor_pool != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device, texture->descriptor_pool, NULL);
    }
    for (size_t i = 0U; i < 2U; ++i) {
        if (!texture->shared_samplers && texture->samplers[i] != VK_NULL_HANDLE) {
            vkDestroySampler(device, texture->samplers[i], NULL);
        }
    }
    if (texture->numeric_mips != NULL) {
        sulfur_graphics_texture_release_idle(texture->numeric_mips);
    }
    vkDestroyImageView(device, texture->data_view, NULL);
    if (!texture->shadow && texture->view != VK_NULL_HANDLE) {
        vkDestroyImageView(device, texture->view, NULL);
    }
    if (texture->image != VK_NULL_HANDLE) {
        vkDestroyImage(device, texture->image, NULL);
    }
    if (texture->memory != VK_NULL_HANDLE) {
        sulfur_device_free_memory(texture->context->device, texture->memory);
    }
    sulfur_memory_budget_release(texture->budget, texture->allocated_size);
    free(texture);
}

static float graphics_srgb_to_linear(float c)
{
    return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
}

static float graphics_linear_to_srgb(float c)
{
    c = fminf(1.0f, fmaxf(0.0f, c));
    return c <= 0.0031308f ? c * 12.92f : 1.055f * powf(c, 1.0f / 2.4f) - 0.055f;
}

static const struct {
    VkFormat linear, srgb;
} graphics_image_formats[] = {
    [SULFUR_IMAGE_RGBA8] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB},
    [SULFUR_IMAGE_RGBA32F] = {VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_UNDEFINED},
    [SULFUR_IMAGE_BC1_RGB] = {VK_FORMAT_BC1_RGB_UNORM_BLOCK, VK_FORMAT_BC1_RGB_SRGB_BLOCK},
    [SULFUR_IMAGE_BC1_RGBA] = {VK_FORMAT_BC1_RGBA_UNORM_BLOCK, VK_FORMAT_BC1_RGBA_SRGB_BLOCK},
    [SULFUR_IMAGE_BC2] = {VK_FORMAT_BC2_UNORM_BLOCK, VK_FORMAT_BC2_SRGB_BLOCK},
    [SULFUR_IMAGE_BC3] = {VK_FORMAT_BC3_UNORM_BLOCK, VK_FORMAT_BC3_SRGB_BLOCK},
    [SULFUR_IMAGE_BC4_UNORM] = {VK_FORMAT_BC4_UNORM_BLOCK, VK_FORMAT_UNDEFINED},
    [SULFUR_IMAGE_BC4_SNORM] = {VK_FORMAT_BC4_SNORM_BLOCK, VK_FORMAT_UNDEFINED},
    [SULFUR_IMAGE_BC5_UNORM] = {VK_FORMAT_BC5_UNORM_BLOCK, VK_FORMAT_UNDEFINED},
    [SULFUR_IMAGE_BC5_SNORM] = {VK_FORMAT_BC5_SNORM_BLOCK, VK_FORMAT_UNDEFINED},
    [SULFUR_IMAGE_BC6H_UFLOAT] = {VK_FORMAT_BC6H_UFLOAT_BLOCK, VK_FORMAT_UNDEFINED},
    [SULFUR_IMAGE_BC6H_SFLOAT] = {VK_FORMAT_BC6H_SFLOAT_BLOCK, VK_FORMAT_UNDEFINED},
    [SULFUR_IMAGE_BC7] = {VK_FORMAT_BC7_UNORM_BLOCK, VK_FORMAT_BC7_SRGB_BLOCK},
    [SULFUR_IMAGE_ETC2_RGB] = {VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK, VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK},
    [SULFUR_IMAGE_ETC2_RGBA1] = {VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK, VK_FORMAT_ETC2_R8G8B8A1_SRGB_BLOCK},
    [SULFUR_IMAGE_ETC2_RGBA8] = {VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK, VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK},
    [SULFUR_IMAGE_EAC_R11_UNORM] = {VK_FORMAT_EAC_R11_UNORM_BLOCK, VK_FORMAT_UNDEFINED},
    [SULFUR_IMAGE_EAC_R11_SNORM] = {VK_FORMAT_EAC_R11_SNORM_BLOCK, VK_FORMAT_UNDEFINED},
    [SULFUR_IMAGE_EAC_RG11_UNORM] = {VK_FORMAT_EAC_R11G11_UNORM_BLOCK, VK_FORMAT_UNDEFINED},
    [SULFUR_IMAGE_EAC_RG11_SNORM] = {VK_FORMAT_EAC_R11G11_SNORM_BLOCK, VK_FORMAT_UNDEFINED},
    [SULFUR_IMAGE_ASTC_4X4] = {VK_FORMAT_ASTC_4x4_UNORM_BLOCK, VK_FORMAT_ASTC_4x4_SRGB_BLOCK},
    [SULFUR_IMAGE_ASTC_5X4] = {VK_FORMAT_ASTC_5x4_UNORM_BLOCK, VK_FORMAT_ASTC_5x4_SRGB_BLOCK},
    [SULFUR_IMAGE_ASTC_5X5] = {VK_FORMAT_ASTC_5x5_UNORM_BLOCK, VK_FORMAT_ASTC_5x5_SRGB_BLOCK},
    [SULFUR_IMAGE_ASTC_6X5] = {VK_FORMAT_ASTC_6x5_UNORM_BLOCK, VK_FORMAT_ASTC_6x5_SRGB_BLOCK},
    [SULFUR_IMAGE_ASTC_6X6] = {VK_FORMAT_ASTC_6x6_UNORM_BLOCK, VK_FORMAT_ASTC_6x6_SRGB_BLOCK},
    [SULFUR_IMAGE_ASTC_8X5] = {VK_FORMAT_ASTC_8x5_UNORM_BLOCK, VK_FORMAT_ASTC_8x5_SRGB_BLOCK},
    [SULFUR_IMAGE_ASTC_8X6] = {VK_FORMAT_ASTC_8x6_UNORM_BLOCK, VK_FORMAT_ASTC_8x6_SRGB_BLOCK},
    [SULFUR_IMAGE_ASTC_8X8] = {VK_FORMAT_ASTC_8x8_UNORM_BLOCK, VK_FORMAT_ASTC_8x8_SRGB_BLOCK},
    [SULFUR_IMAGE_ASTC_10X5] = {VK_FORMAT_ASTC_10x5_UNORM_BLOCK, VK_FORMAT_ASTC_10x5_SRGB_BLOCK},
    [SULFUR_IMAGE_ASTC_10X6] = {VK_FORMAT_ASTC_10x6_UNORM_BLOCK, VK_FORMAT_ASTC_10x6_SRGB_BLOCK},
    [SULFUR_IMAGE_ASTC_10X8] = {VK_FORMAT_ASTC_10x8_UNORM_BLOCK, VK_FORMAT_ASTC_10x8_SRGB_BLOCK},
    [SULFUR_IMAGE_ASTC_10X10] = {VK_FORMAT_ASTC_10x10_UNORM_BLOCK, VK_FORMAT_ASTC_10x10_SRGB_BLOCK},
    [SULFUR_IMAGE_ASTC_12X10] = {VK_FORMAT_ASTC_12x10_UNORM_BLOCK, VK_FORMAT_ASTC_12x10_SRGB_BLOCK},
    [SULFUR_IMAGE_ASTC_12X12] = {VK_FORMAT_ASTC_12x12_UNORM_BLOCK, VK_FORMAT_ASTC_12x12_SRGB_BLOCK},
};

static VkFormat graphics_texture_data_format(VkFormat format)
{
    for (size_t i = 0; format != VK_FORMAT_UNDEFINED && i < sizeof(graphics_image_formats) / sizeof(*graphics_image_formats); ++i) {
        if (graphics_image_formats[i].srgb == format) {
            return graphics_image_formats[i].linear;
        }
    }
    return format;
}

static VkComponentMapping graphics_texture_components(const sulfur_image_layout *layout)
{
    const VkComponentSwizzle components[] = {VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_G,
        VK_COMPONENT_SWIZZLE_B, VK_COMPONENT_SWIZZLE_A, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ONE};
    return (VkComponentMapping){
        layout->swizzle[0] == SULFUR_IMAGE_SWIZZLE_R ? VK_COMPONENT_SWIZZLE_IDENTITY : components[layout->swizzle[0]],
        layout->swizzle[1] == SULFUR_IMAGE_SWIZZLE_G ? VK_COMPONENT_SWIZZLE_IDENTITY : components[layout->swizzle[1]],
        layout->swizzle[2] == SULFUR_IMAGE_SWIZZLE_B ? VK_COMPONENT_SWIZZLE_IDENTITY : components[layout->swizzle[2]],
        layout->swizzle[3] == SULFUR_IMAGE_SWIZZLE_A ? VK_COMPONENT_SWIZZLE_IDENTITY : components[layout->swizzle[3]]};
}

static sulfur_status graphics_texture_upload_buffer(sulfur_graphics_texture *texture, VkBuffer buffer,
    sulfur_graphics_image_region region, size_t layer_bytes, const VkBufferImageCopy *mip_regions)
{
    sulfur_device *sulfur = texture->context->device;
    VkDevice device = sulfur->logical;
    sulfur_graphics_texture *numeric = texture->numeric_mips;
    VkResult result = vkResetCommandPool(device, texture->upload_pool, 0U);
    sulfur_status status = sulfur_vk_status(result);
    if (status == SULFUR_STATUS_SUCCESS) {
        const VkCommandBufferBeginInfo begin = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        };
        result = vkBeginCommandBuffer(texture->upload_command, &begin);
        status = sulfur_vk_status(result);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        graphics_texture_record_upload(texture, texture->upload_command, buffer, region, 0, layer_bytes,
            mip_regions);
        if (numeric != NULL) {
            graphics_texture_record_upload(numeric, texture->upload_command, buffer, region, layer_bytes, layer_bytes, NULL);
        }
        result = vkEndCommandBuffer(texture->upload_command);
        status = sulfur_vk_status(result);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        result = vkResetFences(device, 1U, &texture->upload_fence);
        status = sulfur_vk_status(result);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const VkSubmitInfo submit = {
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .commandBufferCount = 1U,
            .pCommandBuffers = &texture->upload_command,
        };
        result = sulfur_device_queue_submit(sulfur, 1U, &submit, texture->upload_fence);
        status = sulfur_vk_status(result);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        result = sulfur_device_wait_fences(sulfur, 1U, &texture->upload_fence, VK_TRUE, UINT64_MAX);
        status = sulfur_vk_status(result);
        if (status == SULFUR_STATUS_SUCCESS) {
            texture->initialized = true;
            if (numeric != NULL) {
                numeric->initialized = true;
                numeric->revision = texture->context->resource_revision + 1U;
            }
            texture->revision = ++texture->context->resource_revision;
            graphics_texture_invalidate(texture);
        }
    }
    return status;
}

static sulfur_status graphics_texture_upload(sulfur_graphics_texture *texture,
    sulfur_graphics_image_region region, const uint8_t *rgba, const uint8_t *data, const sulfur_image *mip_source)
{
    const size_t pixel_bytes = texture != NULL && texture->upload_format == VK_FORMAT_R32G32B32A32_SFLOAT ? 16U : 4U;
    const uint32_t layers = texture != NULL && texture->separate_data ? 2U : 1U;
    sulfur_graphics_texture *numeric = texture != NULL ? texture->numeric_mips : NULL;
    const uint32_t copies = layers + (numeric != NULL);
    if (texture == NULL || texture->owner_target != NULL || rgba == NULL ||
        region.width == 0U || region.height == 0U ||
        region.x >= texture->width || region.y >= texture->height ||
        region.width > texture->width - region.x ||
        region.height > texture->height - region.y ||
        (mip_source == NULL && (uint64_t)region.width * region.height > SIZE_MAX / (pixel_bytes * copies))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (texture->frame_references != 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (texture->authored_levels != (mip_source != NULL)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    VkBufferImageCopy mip_regions[32];
    size_t layer_bytes = mip_source == NULL ? (size_t)region.width * region.height * pixel_bytes : 0;
    if (mip_source != NULL) {
        const bool whole = region.x == 0 && region.y == 0 && region.width == texture->width &&
            region.height == texture->height;
        if (texture->mip_levels != sulfur_image_mip_level_count(mip_source) ||
            texture->mip_levels > sizeof(mip_regions) / sizeof(*mip_regions)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (!whole && (!texture->block_compressed || texture->mip_levels != 1 ||
            region.x % mip_source->block_width != 0 || region.y % mip_source->block_height != 0 ||
            (region.width % mip_source->block_width != 0 && region.width != texture->width - region.x) ||
            (region.height % mip_source->block_height != 0 && region.height != texture->height - region.y))) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        for (uint32_t i = 0; i < texture->mip_levels; ++i) {
            sulfur_image_information level;
            const void *bytes;
            const sulfur_status status = sulfur_image_get_mip_level(mip_source, i, &level, &bytes);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            const uint32_t depth = texture->depth >> i;
            mip_regions[i] = (VkBufferImageCopy){.bufferOffset = layer_bytes,
                .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i, 0U, texture->array_layers},
                .imageOffset = {(int32_t)region.x, (int32_t)region.y, 0},
                .imageExtent = {level.width, level.height, depth != 0 ? depth : 1U}};
            if (level.byte_count > SIZE_MAX / copies - layer_bytes) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            layer_bytes += level.byte_count;
        }
    }
    sulfur_device *sulfur = texture->context->device;
    sulfur_buffer *staging = NULL;
    uint8_t *converted = NULL;
    const uint8_t *upload_bytes = rgba;
    const sulfur_buffer_description staging_desc = {
        .size = layer_bytes * copies,
        .usage = SULFUR_BUFFER_TRANSFER_SOURCE,
        .preference = SULFUR_MEMORY_HOST,
        .required = {.host_visible = true},
        .preferred = {.host_coherent = true},
    };
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (texture->premultiplied) {
        converted = malloc((size_t)staging_desc.size);
        if (converted == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        size_t pixel_count = (size_t)region.width * region.height;
        for (size_t i = 0U; i < pixel_count; ++i) {
            uint8_t a_byte = rgba[i * 4U + 3U];
            if (a_byte == 0U) {
                memset(&converted[i * 4U], 0, 4U);
            } else if (a_byte == 255U) {
                memcpy(&converted[i * 4U], &rgba[i * 4U], 4U);
            } else {
                float a = (float)a_byte / 255.0f;
                for (size_t c = 0U; c < 3U; ++c) {
                    float lin = graphics_srgb_to_linear((float)rgba[i * 4U + c] / 255.0f) * a;
                    converted[i * 4U + c] =
                        (uint8_t)lroundf(graphics_linear_to_srgb(lin) * 255.0f);
                }
                converted[i * 4U + 3U] = a_byte;
            }
        }
        upload_bytes = converted;
    }
    status = sulfur_buffer_create_budgeted(sulfur, &staging_desc, texture->budget,
                                           &staging);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_buffer_write(staging, 0U, upload_bytes, layer_bytes);
    }
    if (status == SULFUR_STATUS_SUCCESS && copies == 2U) {
        status = sulfur_buffer_write(staging, layer_bytes, data != NULL ? data : rgba, layer_bytes);
    }
    free(converted);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = graphics_texture_upload_buffer(texture, staging->handle, region, layer_bytes,
            mip_source != NULL ? mip_regions : NULL);
    }
    sulfur_buffer_destroy(staging);
    return status;
}

sulfur_status sulfur_graphics_texture_update(sulfur_graphics_texture *texture,
    sulfur_graphics_image_region region, const uint8_t *rgba)
{
    if (texture != NULL && texture->hdr) return SULFUR_STATUS_INVALID_ARGUMENT;
    return graphics_texture_upload(texture, region, rgba, NULL, NULL);
}

static sulfur_status graphics_texture_create_pixels(sulfur_graphics_context *context,
    uint32_t width, uint32_t height, const uint8_t *rgba, const uint8_t *data, bool premultiplied, VkFormat format,
    bool mipmaps, const sulfur_image *mip_source, const sulfur_graphics_texture *orientation_source,
    struct sulfur_memory_budget *budget, bool shader_storage, sulfur_graphics_texture **texture)
{
    if (context == NULL || texture == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *texture = NULL;
    const bool hdr = format == VK_FORMAT_R32G32B32A32_SFLOAT;
    const bool block_compressed = orientation_source == NULL && mip_source != NULL && mip_source->block_width > 1;
    const size_t pixel_bytes = hdr ? 16U : 4U;
    sulfur_image_layout layout = {.dimensions = 2, .depth = 1, .layers = 1, .faces = 1,
        .swizzle = {SULFUR_IMAGE_SWIZZLE_R, SULFUR_IMAGE_SWIZZLE_G, SULFUR_IMAGE_SWIZZLE_B, SULFUR_IMAGE_SWIZZLE_A}};
    if (mip_source != NULL) {
        sulfur_image_get_layout(mip_source, &layout);
    }
    if ((layout.dimensions == 3 && layout.array) || layout.layers > UINT32_MAX / layout.faces) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const uint32_t image_layers = layout.layers * layout.faces;
    const uint32_t layers = image_layers + (data != NULL);
    const VkImageType image_type = layout.dimensions == 3 ? VK_IMAGE_TYPE_3D :
        layout.dimensions == 1 ? VK_IMAGE_TYPE_1D : VK_IMAGE_TYPE_2D;
    VkImageViewType view_type = VK_IMAGE_VIEW_TYPE_2D;
    if (layout.faces == 6) {
        view_type = layout.array ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY : VK_IMAGE_VIEW_TYPE_CUBE;
    } else if (image_type == VK_IMAGE_TYPE_3D) {
        view_type = VK_IMAGE_VIEW_TYPE_3D;
    } else if (image_type == VK_IMAGE_TYPE_1D) {
        view_type = layout.array ? VK_IMAGE_VIEW_TYPE_1D_ARRAY : VK_IMAGE_VIEW_TYPE_1D;
    } else if (layout.array) {
        view_type = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    }
    if (context->device == NULL || context->texture_descriptor_layout == VK_NULL_HANDLE ||
        width == 0U || height == 0U ||
        width > INT32_MAX || height > INT32_MAX ||
        (mip_source == NULL && (uint64_t)width * height > SIZE_MAX / (pixel_bytes * layers)) ||
        context->texture_count == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_device *sulfur = context->device;
    VkDevice device = sulfur->logical;
    if (view_type == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY) {
        VkPhysicalDeviceFeatures features;
        vkGetPhysicalDeviceFeatures(sulfur->physical, &features);
        if (!features.imageCubeArray) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
    }
    const VkFormat data_format = graphics_texture_data_format(format);
    const VkFormat storage_format = orientation_source != NULL ? data_format : format;
    VkFormatProperties properties;
    vkGetPhysicalDeviceFormatProperties(sulfur->physical, format,
                                        &properties);
    const VkFormatFeatureFlags sampling = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    const VkFormatFeatureFlags upload = sampling | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    if ((properties.optimalTilingFeatures & upload) != upload) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    bool supports_data_view = !premultiplied;
    if (supports_data_view && data_format != format) {
        VkFormatProperties data_properties;
        vkGetPhysicalDeviceFormatProperties(sulfur->physical, data_format, &data_properties);
        supports_data_view = (data_properties.optimalTilingFeatures & sampling) == sampling;
    }
    const VkImageCreateFlags flags = (supports_data_view && data_format != format ?
        VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0U) | (layout.faces == 6 ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0U);
    uint32_t levels = mip_source != NULL ? sulfur_image_mip_level_count(mip_source) : 1;
    if (mipmaps && mip_source == NULL) {
        for (uint32_t dim = width > height ? width : height; dim > 1U; dim /= 2U) {
            ++levels;
        }
    }
    const VkFormatFeatureFlags blit = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
    const bool generate_mipmaps = mip_source == NULL && levels > 1U;
    if (generate_mipmaps && (properties.optimalTilingFeatures & blit) != blit) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
        (orientation_source != NULL || shader_storage ? VK_IMAGE_USAGE_STORAGE_BIT : 0U);
    if (orientation_source != NULL && data_format != format &&
        (!supports_data_view || sulfur->info->vulkan_api_version < VK_API_VERSION_1_1)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    VkImageFormatProperties image_properties;
    VkResult format_result = vkGetPhysicalDeviceImageFormatProperties(sulfur->physical,
        storage_format, image_type, VK_IMAGE_TILING_OPTIMAL,
        usage, flags,
        &image_properties);
    if (format_result != VK_SUCCESS) {
        return format_result == VK_ERROR_FORMAT_NOT_SUPPORTED ? SULFUR_STATUS_UNSUPPORTED :
            sulfur_vk_status(format_result);
    }
    if (width > image_properties.maxExtent.width || height > image_properties.maxExtent.height ||
        layout.depth > image_properties.maxExtent.depth ||
        layers > image_properties.maxArrayLayers || levels > image_properties.maxMipLevels) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_graphics_texture *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->context = context;
    created->mip_levels = levels;
    created->authored_levels = mip_source != NULL;
    created->block_compressed = block_compressed;
    created->reoriented = orientation_source != NULL;
    created->hdr = hdr;
    created->upload_format = format;
    created->width = width;
    created->height = height;
    created->depth = layout.depth;
    created->array_layers = image_layers;
    created->view_type = view_type;
    created->components = graphics_texture_components(&layout);
    created->premultiplied = premultiplied;
    created->supports_data_view = supports_data_view;
    created->separate_data = data != NULL;
    created->shader_storage = shader_storage;
    created->usage = usage;
    const VkImageCreateInfo image_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .flags = flags,
        .imageType = image_type,
        .format = storage_format,
        .extent = {width, height, layout.depth},
        .mipLevels = levels,
        .arrayLayers = layers,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VkResult result = vkCreateImage(device, &image_info, NULL, &created->image);
    if (result == VK_SUCCESS) {
        VkMemoryRequirements requirements;
        vkGetImageMemoryRequirements(device, created->image, &requirements);
        uint32_t memory_type = UINT32_MAX;
        for (uint32_t pass = 0U; pass < 2U && memory_type == UINT32_MAX; ++pass) {
            for (uint32_t i = 0U; i < sulfur->memory_properties.memoryTypeCount; ++i) {
                if ((requirements.memoryTypeBits & (1U << i)) != 0U &&
                    (pass != 0U || (sulfur->memory_properties.memoryTypes[i].propertyFlags &
                                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0U)) {
                    memory_type = i;
                    break;
                }
            }
        }
        if (memory_type == UINT32_MAX) {
            graphics_texture_cleanup(created);
            return SULFUR_STATUS_UNSUPPORTED;
        }
        const VkMemoryAllocateInfo allocation = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = requirements.size,
            .memoryTypeIndex = memory_type,
        };
        if (!sulfur_memory_budget_acquire(budget, requirements.size)) {
            graphics_texture_cleanup(created);
            return SULFUR_STATUS_INVALID_RANGE;
        }
        created->budget = budget;
        created->allocated_size = requirements.size;
        result = sulfur_device_allocate_memory(context->device, &allocation, &created->memory);
    }
    if (result == VK_SUCCESS) {
        result = vkBindImageMemory(device, created->image, created->memory, 0U);
    }
    if (result == VK_SUCCESS) {
        const VkImageViewUsageCreateInfo view_usage = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO,
            .usage = VK_IMAGE_USAGE_SAMPLED_BIT};
        const VkImageViewCreateInfo view_info = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .pNext = storage_format != format ? &view_usage : NULL,
            .image = created->image,
            .viewType = view_type,
            .format = format,
            .components = created->components,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, levels, 0U, image_layers},
        };
        result = vkCreateImageView(device, &view_info, NULL, &created->view);
    }
    if (result == VK_SUCCESS) {
        created->shared_samplers = true;
        const sulfur_graphics_map_sampling sampling = {.sampler = {
            .mipmapped = view_type != VK_IMAGE_VIEW_TYPE_2D && levels > 1U}};
        for (uint32_t i = 0; i < 2U; ++i) {
            const sulfur_graphics_material_map map = {created, (sulfur_graphics_filter)i};
            const sulfur_status status = graphics_material_sampler(context, sampling,
                map, &created->samplers[i]);
            if (status != SULFUR_STATUS_SUCCESS) {
                graphics_texture_cleanup(created);
                return status;
            }
        }
    }
    if (result == VK_SUCCESS) {
        const VkDescriptorPoolSize size = {
            .type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 2U,
        };
        const VkDescriptorPoolCreateInfo pool_info = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .maxSets = 2U,
            .poolSizeCount = 1U,
            .pPoolSizes = &size,
        };
        result = vkCreateDescriptorPool(device, &pool_info, NULL,
                                        &created->descriptor_pool);
    }
    if (result == VK_SUCCESS) {
        const VkDescriptorSetLayout layouts[2] = {
            context->texture_descriptor_layout, context->texture_descriptor_layout,
        };
        const VkDescriptorSetAllocateInfo set_info = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = created->descriptor_pool,
            .descriptorSetCount = 2U,
            .pSetLayouts = layouts,
        };
        result = vkAllocateDescriptorSets(device, &set_info, created->descriptor_sets);
    }
    if (result == VK_SUCCESS && orientation_source == NULL) {
        const VkCommandPoolCreateInfo pool_info = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
            .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
            .queueFamilyIndex = sulfur->queue_family,
        };
        result = vkCreateCommandPool(device, &pool_info, NULL,
                                     &created->upload_pool);
    }
    if (result == VK_SUCCESS && orientation_source == NULL) {
        const VkCommandBufferAllocateInfo command_info = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = created->upload_pool,
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1U,
        };
        result = vkAllocateCommandBuffers(device, &command_info,
                                          &created->upload_command);
    }
    if (result == VK_SUCCESS && orientation_source == NULL) {
        const VkFenceCreateInfo fence_info = {
            .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        };
        result = vkCreateFence(device, &fence_info, NULL, &created->upload_fence);
    }
    if (result != VK_SUCCESS) {
        graphics_texture_cleanup(created);
        return sulfur_vk_status(result);
    }
    for (uint32_t i = 0U; i < 2U; ++i) {
        const VkDescriptorImageInfo image = {
            .sampler = created->samplers[i],
            .imageView = created->view,
            .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
        const VkWriteDescriptorSet write = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = created->descriptor_sets[i],
            .dstBinding = 0U,
            .descriptorCount = 1U,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &image,
        };
        vkUpdateDescriptorSets(device, 1U, &write, 0U, NULL);
    }
    sulfur_status status = orientation_source != NULL ?
        graphics_texture_reorient(created, orientation_source, &layout, data_format,
            graphics_texture_data_format(orientation_source->upload_format)) :
        rgba != NULL ? graphics_texture_upload(created, (sulfur_graphics_image_region){0U, 0U, width, height},
            rgba, data, mip_source) : SULFUR_STATUS_SUCCESS;
    if (status != SULFUR_STATUS_SUCCESS) {
        graphics_texture_cleanup(created);
        return status;
    }
    if (orientation_source != NULL) {
        created->revision = ++context->resource_revision;
    }
    ++context->texture_count;
    *texture = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status graphics_texture_upload_rgba_buffer(sulfur_graphics_context *context,
    uint32_t width, uint32_t height, const sulfur_buffer *buffer, sulfur_graphics_texture **texture)
{
    if (!context || !texture || !buffer || buffer->device != context->device ||
        (uint64_t)width * height > buffer->size / 4U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_graphics_texture *image = *texture;
    if (image && image->frame_references != 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (!image) {
        status = graphics_texture_create_pixels(context, width, height, NULL, NULL, false, VK_FORMAT_R8G8B8A8_SRGB,
            false, NULL, NULL, NULL, false, &image);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = graphics_texture_upload_buffer(image, buffer->handle,
            (sulfur_graphics_image_region){.width = width, .height = height}, (size_t)width * height * 4U, NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *texture = image;
    } else if (!*texture && image) {
        sulfur_graphics_texture_release(image);
    }
    return status;
}

sulfur_status sulfur_graphics_texture_create_budgeted(sulfur_graphics_context *context,
    uint32_t width, uint32_t height, const uint8_t *rgba, bool premultiplied,
    struct sulfur_memory_budget *budget, sulfur_graphics_texture **texture)
{
    if (!rgba) {
        if (texture) {
            *texture = NULL;
        }
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return graphics_texture_create_pixels(context, width, height, rgba, NULL, premultiplied, VK_FORMAT_R8G8B8A8_SRGB,
        false, NULL, NULL, budget, false, texture);
}

sulfur_status sulfur_graphics_storage_texture_create(sulfur_graphics_context *context,
    uint32_t width, uint32_t height, sulfur_image_pixel_format format, sulfur_graphics_texture **texture)
{
    if (texture == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *texture = NULL;
    if (format != SULFUR_IMAGE_RGBA8 && format != SULFUR_IMAGE_RGBA32F) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const VkFormat storage = format == SULFUR_IMAGE_RGBA8 ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_R32G32B32A32_SFLOAT;
    return graphics_texture_create_pixels(context, width, height, NULL, NULL, false, storage,
        false, NULL, NULL, NULL, true, texture);
}

sulfur_status sulfur_graphics_texture_create(sulfur_graphics_context *context,
                                             uint32_t width, uint32_t height,
                                             const uint8_t *rgba,
                                             sulfur_graphics_texture **texture)
{
    return sulfur_graphics_texture_create_budgeted(context, width, height, rgba, false, NULL,
                                                    texture);
}

static VkFormat graphics_image_format(const sulfur_image_information *info)
{
    if ((unsigned)info->pixel_format >= sizeof(graphics_image_formats) / sizeof(*graphics_image_formats)) {
        return VK_FORMAT_UNDEFINED;
    }
    return info->color_encoding == SULFUR_IMAGE_COLOR_SRGB ? graphics_image_formats[info->pixel_format].srgb :
        graphics_image_formats[info->pixel_format].linear;
}

sulfur_status sulfur_graphics_texture_create_material(sulfur_graphics_context *context,
    const sulfur_image *image, bool mipmaps, bool numeric_mipmaps, sulfur_graphics_texture **texture)
{
    if (texture == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *texture = NULL;
    sulfur_image_information info;
    const void *pixels;
    sulfur_status status = sulfur_image_get_mip_level(image, 0, &info, &pixels);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const uint8_t *data = NULL;
    if (info.has_separate_data) status = sulfur_image_get_data_pixels(image, &data);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const VkFormat format = graphics_image_format(&info);
    sulfur_image_layout layout;
    sulfur_image_get_layout(image, &layout);
    const sulfur_image *authored = sulfur_image_mip_level_count(image) > 1 || info.pixel_format >= SULFUR_IMAGE_BC1_RGB ||
        layout.dimensions != 2 || layout.array || layout.faces != 1 ? image : NULL;
    if (format == VK_FORMAT_UNDEFINED) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    mipmaps |= numeric_mipmaps;
    if (image->gpu_variant != NULL && (!mipmaps || sulfur_image_mip_level_count(image) > 1 ||
        (info.width == 1 && info.height == 1 && layout.depth == 1))) {
        const sulfur_image *variants[3] = {0};
        for (const sulfur_image *variant = image->gpu_variant; variant != NULL; variant = variant->gpu_variant) {
            const sulfur_image_pixel_format target = variant->info.pixel_format;
            const unsigned priority = target == SULFUR_IMAGE_ASTC_4X4 ? 0U :
                (target == SULFUR_IMAGE_BC7) == image->basis_uastc ? 1U : 2U;
            variants[priority] = variant;
        }
        for (size_t i = 0; i < sizeof(variants) / sizeof(*variants); ++i) {
            const sulfur_image *variant = variants[i];
            if (variant == NULL) {
                continue;
            }
            status = graphics_texture_create_pixels(context, info.width, info.height, variant->pixels, NULL, false,
                graphics_image_format(&variant->info), false, variant, NULL, NULL, false, texture);
            if (status == SULFUR_STATUS_SUCCESS && numeric_mipmaps && !(*texture)->supports_data_view) {
                sulfur_graphics_texture_release_idle(*texture);
                *texture = NULL;
                status = SULFUR_STATUS_UNSUPPORTED;
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                (*texture)->compressed_variant = true;
            }
            if (status != SULFUR_STATUS_UNSUPPORTED) {
                return status;
            }
        }
    }
    if (layout.flip_x || layout.flip_y || layout.flip_z) {
        sulfur_graphics_texture *source = NULL;
        status = graphics_texture_create_pixels(context, info.width, info.height, pixels, NULL, false,
            format, false, image, NULL, NULL, false, &source);
        if (status == SULFUR_STATUS_SUCCESS) {
            const VkFormat oriented_format = info.color_encoding == SULFUR_IMAGE_COLOR_SRGB ?
                VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R32G32B32A32_SFLOAT;
            status = graphics_texture_create_pixels(context, info.width, info.height, pixels, NULL, false,
                oriented_format, false, image, source, NULL, false, texture);
            sulfur_graphics_texture_release_idle(source);
        }
        return status;
    }
    status = graphics_texture_create_pixels(context, info.width, info.height, pixels, mipmaps ? NULL : data,
        false, format, mipmaps, authored, NULL, NULL, false, texture);
    if (status == SULFUR_STATUS_SUCCESS && authored == NULL && format == VK_FORMAT_R8G8B8A8_SRGB &&
        (numeric_mipmaps || (mipmaps && data != NULL))) {
        status = graphics_texture_create_pixels(context, info.width, info.height, data != NULL ? data : (const uint8_t *)pixels,
            NULL, false, VK_FORMAT_R8G8B8A8_UNORM, numeric_mipmaps, NULL, NULL, NULL, false, &(*texture)->numeric_mips);
        if (status != SULFUR_STATUS_SUCCESS) {
            sulfur_graphics_texture_release_idle(*texture);
            *texture = NULL;
        }
    }
    return status;
}

sulfur_status sulfur_graphics_texture_create_from_image(sulfur_graphics_context *context,
    const sulfur_image *image, sulfur_graphics_texture **texture)
{
    return sulfur_graphics_texture_create_material(context, image, false, false, texture);
}

sulfur_status sulfur_graphics_texture_get_native(const sulfur_graphics_texture *texture,
    VkImageViewType *view_type, VkDescriptorImageInfo *descriptor)
{
    if (texture == NULL || view_type == NULL || descriptor == NULL || !texture->initialized ||
        texture->shadow || texture->release_pending) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (texture->owner_target != NULL && texture->owner_target->frame_active) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    *view_type = texture->view_type;
    *descriptor = (VkDescriptorImageInfo){.sampler = texture->samplers[SULFUR_GRAPHICS_FILTER_LINEAR],
        .imageView = texture->view, .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status graphics_texture_update_image(sulfur_graphics_texture *texture,
    sulfur_graphics_image_region region, const sulfur_image *image, const uint8_t *frame_pixels)
{
    if (texture == NULL || texture->premultiplied) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (const sulfur_image *variant = image != NULL ? image->gpu_variant : NULL;
         variant != NULL; variant = variant->gpu_variant) {
        if (texture->upload_format == graphics_image_format(&variant->info)) {
            image = variant;
            break;
        }
    }
    sulfur_image_information info;
    const void *pixels;
    sulfur_status status = sulfur_image_get_mip_level(image, 0, &info, &pixels);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_image_layout layout;
    sulfur_image_get_layout(image, &layout);
    if (texture->view_type != VK_IMAGE_VIEW_TYPE_2D || texture->reoriented || layout.dimensions != 2 ||
        layout.array || layout.faces != 1 || layout.flip_x || layout.flip_y || layout.flip_z) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const VkComponentMapping components = graphics_texture_components(&layout);
    if (region.width != info.width || region.height != info.height ||
        memcmp(&texture->components, &components, sizeof(components)) != 0 ||
        texture->upload_format != graphics_image_format(&info) || (info.has_separate_data && !texture->separate_data && texture->numeric_mips == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint8_t *data = NULL;
    if (info.has_separate_data) status = sulfur_image_get_data_pixels(image, &data);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    return graphics_texture_upload(texture, region, frame_pixels != NULL ? frame_pixels : pixels,
        data, frame_pixels == NULL && texture->authored_levels ? image : NULL);
}

sulfur_status sulfur_graphics_texture_update_from_image(sulfur_graphics_texture *texture,
    sulfur_graphics_image_region region, const sulfur_image *image)
{
    return graphics_texture_update_image(texture, region, image, NULL);
}

sulfur_status sulfur_graphics_texture_update_image_frame(sulfur_graphics_texture *texture,
    const sulfur_image *image, uint32_t frame_index)
{
    sulfur_image_frame frame;
    const sulfur_status status = sulfur_image_get_animation_frame(image, frame_index, &frame);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (texture == NULL || texture->width != image->info.width || texture->height != image->info.height) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return graphics_texture_update_image(texture, (sulfur_graphics_image_region){
        .width = image->info.width, .height = image->info.height,
    }, image, frame.pixels);
}

sulfur_status sulfur_graphics_texture_destroy(sulfur_graphics_texture *texture)
{
    if (texture == NULL || texture->owner_target != NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (texture->frame_references != 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    VkResult result = graphics_wait_for_release(texture->context);
    if (result != VK_SUCCESS) {
        return sulfur_vk_status(result);
    }
    sulfur_graphics_texture_release_idle(texture);
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_graphics_texture_release(sulfur_graphics_texture *texture)
{
    if (texture == NULL || texture->owner_target != NULL || texture->frame_owned) {
        return;
    }
    sulfur_status status = sulfur_graphics_texture_destroy(texture);
    if (status == SULFUR_STATUS_RESOURCE_BUSY) {
        texture->release_pending = true;
        texture->frame_owned = true;
        graphics_texture_invalidate(texture);
    } else if (status == SULFUR_STATUS_DEVICE_LOST) {
        sulfur_graphics_texture_release_idle(texture);
    }
}

void sulfur_graphics_texture_release_idle(sulfur_graphics_texture *texture)
{
    --texture->context->texture_count;
    graphics_texture_cleanup(texture);
}

sulfur_status graphics_select_device(sulfur_graphics_context *context,
                                             VkSurfaceKHR surface)
{
    if (context->device != NULL) {
        if (surface == VK_NULL_HANDLE) {
            return SULFUR_STATUS_SUCCESS;
        }
        return sulfur_device_can_present(context->device, surface) ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_status status = sulfur_scheduler_place_graphics(context->device_context, surface, &context->device);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(context->device->physical, &properties);
    const VkPhysicalDeviceLimits *limits = &properties.limits;
    const uint32_t samples[] = {limits->maxPerStageDescriptorSamplers, limits->maxPerStageDescriptorSampledImages,
        limits->maxDescriptorSetSamplers, limits->maxDescriptorSetSampledImages};
    context->material_sample_limit = samples[0];
    for (size_t i = 1; i < sizeof(samples) / sizeof(*samples); ++i) {
        if (samples[i] < context->material_sample_limit) {
            context->material_sample_limit = samples[i];
        }
    }
    context->material_varying_limit = limits->maxVertexOutputComponents < limits->maxFragmentInputComponents ?
        limits->maxVertexOutputComponents : limits->maxFragmentInputComponents;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status graphics_allocate_target_image(sulfur_graphics_target *target, uint32_t width,
    uint32_t height, VkFormat format, VkImageAspectFlags aspect, VkImageUsageFlags usage, VkImage *image,
    VkDeviceMemory *memory, VkDeviceSize *allocated, VkImageView *view)
{
    sulfur_device *sulfur = target->context->device;
    VkDevice device = sulfur->logical;
    const VkImageCreateInfo image_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = format,
        .extent = {width, height, 1U},
        .mipLevels = 1U,
        .arrayLayers = 1U,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VkResult result = vkCreateImage(device, &image_info, NULL, image);
    if (result != VK_SUCCESS) {
        return sulfur_vk_status(result);
    }
    VkMemoryRequirements requirements;
    vkGetImageMemoryRequirements(device, *image, &requirements);
    if (target->shadow_max_bytes != 0U && requirements.size > target->shadow_max_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint32_t memory_type = UINT32_MAX;
    for (uint32_t pass = 0U; pass < 2U && memory_type == UINT32_MAX; ++pass) {
        for (uint32_t i = 0U; i < sulfur->memory_properties.memoryTypeCount; ++i) {
            if ((requirements.memoryTypeBits & (1U << i)) != 0U &&
                (pass != 0U || (sulfur->memory_properties.memoryTypes[i].propertyFlags &
                                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0U)) {
                memory_type = i;
                break;
            }
        }
    }
    if (memory_type == UINT32_MAX) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const VkMemoryAllocateInfo allocation = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = requirements.size,
        .memoryTypeIndex = memory_type,
    };
    if (target->budget != NULL && !sulfur_memory_budget_acquire(target->budget, requirements.size)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    result = sulfur_device_allocate_memory(sulfur, &allocation, memory);
    if (result == VK_SUCCESS) {
        *allocated = requirements.size;
    } else {
        sulfur_memory_budget_release(target->budget, requirements.size);
    }
    if (result == VK_SUCCESS) {
        result = vkBindImageMemory(device, *image, *memory, 0U);
    }
    if (result == VK_SUCCESS) {
        const VkImageViewCreateInfo view_info = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = *image,
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = format,
            .subresourceRange = {aspect, 0U, 1U, 0U, 1U},
        };
        result = vkCreateImageView(device, &view_info, NULL, view);
    }
    return sulfur_vk_status(result);
}

static sulfur_status graphics_allocate_depth_image(sulfur_graphics_target *target, uint32_t width, uint32_t height,
    VkImageUsageFlags usage, VkImage *image, VkDeviceMemory *memory, VkDeviceSize *allocated, VkImageView *view)
{
    return graphics_allocate_target_image(target, width, height, target->depth_format, VK_IMAGE_ASPECT_DEPTH_BIT,
        usage, image, memory, allocated, view);
}

static void graphics_release_depth_image(sulfur_graphics_target *target, VkImage *image, VkDeviceMemory *memory,
    VkDeviceSize *allocated, VkImageView *view)
{
    VkDevice device = target->context->device->logical;
    if (*view != VK_NULL_HANDLE) {
        vkDestroyImageView(device, *view, NULL);
        *view = VK_NULL_HANDLE;
    }
    if (*image != VK_NULL_HANDLE) {
        vkDestroyImage(device, *image, NULL);
        *image = VK_NULL_HANDLE;
    }
    if (*memory != VK_NULL_HANDLE) {
        sulfur_device_free_memory(target->context->device, *memory);
        *memory = VK_NULL_HANDLE;
        sulfur_memory_budget_release(target->budget, *allocated);
        *allocated = 0U;
    }
}

static sulfur_status graphics_make_depth(sulfur_graphics_target *target,
                                         uint32_t width, uint32_t height)
{
    sulfur_device *sulfur = target->context->device;
    const VkFormat formats[] = {VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM};
    const VkImageUsageFlags base_usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
        (target->shadow_atlas ? VK_IMAGE_USAGE_SAMPLED_BIT : 0U);
    const VkFormatFeatureFlags features = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT |
        (target->shadow_atlas ? VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT : 0U);
    VkImageUsageFlags usage = base_usage;
    for (uint32_t attempt = target->shadow_atlas ? 1U : 0U; attempt < 2U &&
         target->depth_format == VK_FORMAT_UNDEFINED; ++attempt) {
        usage = base_usage | (attempt == 0U ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0U);
        for (size_t i = 0U; i < 2U; ++i) {
            VkFormatProperties properties;
            vkGetPhysicalDeviceFormatProperties(sulfur->physical, formats[i], &properties);
            VkImageFormatProperties image_properties;
            if ((properties.optimalTilingFeatures & features) == features &&
                vkGetPhysicalDeviceImageFormatProperties(sulfur->physical, formats[i], VK_IMAGE_TYPE_2D,
                    VK_IMAGE_TILING_OPTIMAL, usage, 0U, &image_properties) == VK_SUCCESS &&
                width <= image_properties.maxExtent.width && height <= image_properties.maxExtent.height) {
                target->depth_format = formats[i];
                break;
            }
        }
    }
    if (target->depth_format == VK_FORMAT_UNDEFINED) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    target->depth_copyable = (usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0U;
    return graphics_allocate_depth_image(target, width, height, usage, &target->depth_image, &target->depth_memory,
        &target->depth_allocated_size, &target->depth_view);
}

static void graphics_trace_wsi(const sulfur_graphics_target *target,
    const char *operation, uint32_t image, VkResult result)
{
    if (!target->trace_wsi) {
        return;
    }
    struct timespec timestamp = {0};
    (void)sulfur_monotonic_time(&timestamp);
    fprintf(stderr, "Sulfur WSI %jd.%09ld target=%p %s generation=%" PRIu64
        " submission=%" PRIu64 " image=%" PRIu32 " result=%d acquire_pending=%d present_fences=%d\n",
        (intmax_t)timestamp.tv_sec, timestamp.tv_nsec, (const void *)target, operation,
        target->swapchain_generation, target->submission_id, image, (int)result,
        target->acquire_pending, target->present_fences != NULL);
    fflush(stderr);
}

static void graphics_destroy_present_sync(VkDevice device, uint32_t count,
    VkSemaphore *rendered, VkFence *present_fences, bool *presented)
{
    for (uint32_t i = 0U; i < count; ++i) {
        if (rendered != NULL) {
            vkDestroySemaphore(device, rendered[i], NULL);
        }
        if (present_fences != NULL) {
            vkDestroyFence(device, present_fences[i], NULL);
        }
    }
    free(rendered);
    free(present_fences);
    free(presented);
}

static VkResult graphics_finish_presentations(sulfur_device *device, uint32_t count,
    const VkFence *fences, const bool *presented, bool wait)
{
    for (uint32_t i = 0U; fences != NULL && presented != NULL && i < count; ++i) {
        if (presented[i]) {
            VkResult result = wait ? sulfur_device_wait_fences(device, 1U, &fences[i], VK_TRUE, UINT64_MAX) :
                vkGetFenceStatus(device->logical, fences[i]);
            if (result != VK_SUCCESS) {
                return result;
            }
        }
    }
    return VK_SUCCESS;
}

static void graphics_destroy_swapchain(sulfur_graphics_target *target)
{
    VkDevice device = target->context->device->logical;
    graphics_destroy_post(target);
    if (target->framebuffers != NULL) {
        for (uint32_t i = 0U; i < target->image_count; ++i) {
            if (target->framebuffers[i] != VK_NULL_HANDLE) {
                vkDestroyFramebuffer(device, target->framebuffers[i], NULL);
            }
        }
    }
    if (target->views != NULL) {
        for (uint32_t i = 0U; i < target->image_count; ++i) {
            if (target->views[i] != VK_NULL_HANDLE) {
                vkDestroyImageView(device, target->views[i], NULL);
            }
        }
    }
    if (target->depth_view != VK_NULL_HANDLE) {
        vkDestroyImageView(device, target->depth_view, NULL);
        target->depth_view = VK_NULL_HANDLE;
    }
    if (target->depth_image != VK_NULL_HANDLE) {
        vkDestroyImage(device, target->depth_image, NULL);
        target->depth_image = VK_NULL_HANDLE;
    }
    if (target->depth_memory != VK_NULL_HANDLE) {
        sulfur_device_free_memory(target->context->device, target->depth_memory);
        target->depth_memory = VK_NULL_HANDLE;
        sulfur_memory_budget_release(target->budget, target->depth_allocated_size);
        target->depth_allocated_size = 0U;
    }
    target->depth_format = VK_FORMAT_UNDEFINED;
    graphics_destroy_present_sync(device, target->image_count, target->rendered,
                                  target->present_fences, target->presented);
    free(target->framebuffers);
    free(target->views);
    free(target->images);
    target->framebuffers = NULL;
    target->views = NULL;
    target->images = NULL;
    target->rendered = NULL;
    target->present_fences = NULL;
    target->presented = NULL;
    target->image_count = 0U;
    if (target->pipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, target->pipeline, NULL);
        target->pipeline = VK_NULL_HANDLE;
    }
    for (size_t kind = 0U; kind < SULFUR_GRAPHICS_GEOMETRY_PIPELINE_COUNT; ++kind) {
        for (size_t i = 0U; i < 5U; ++i) {
            for (size_t state = 0U; state < 32U; ++state) {
                for (size_t normals = 0; normals < 2; ++normals) {
                    VkPipeline *pipeline = &target->geometry_pipelines[kind][i][state][normals];
                    if (*pipeline != VK_NULL_HANDLE) {
                        vkDestroyPipeline(device, *pipeline, NULL);
                        *pipeline = VK_NULL_HANDLE;
                    }
                }
            }
        }
        VkPipelineLayout *layout = &target->geometry_pipeline_layouts[kind];
        if (*layout != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(device, *layout, NULL);
            *layout = VK_NULL_HANDLE;
        }
    }
    if (target->composite_blend_pipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, target->composite_blend_pipeline, NULL);
        target->composite_blend_pipeline = VK_NULL_HANDLE;
    }
    if (target->composite_replace_pipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, target->composite_replace_pipeline, NULL);
        target->composite_replace_pipeline = VK_NULL_HANDLE;
    }
    if (target->composite_pipeline_layout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device, target->composite_pipeline_layout, NULL);
        target->composite_pipeline_layout = VK_NULL_HANDLE;
    }
    if (target->pipeline_layout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device, target->pipeline_layout, NULL);
        target->pipeline_layout = VK_NULL_HANDLE;
    }
    if (target->optical_visibility != NULL) {
        sulfur_graphics_target_destroy(target->optical_visibility);
        target->optical_visibility = NULL;
    }
    vkDestroyDescriptorPool(device, target->optical_order_pool, NULL);
    target->optical_order_pool = VK_NULL_HANDLE;
    vkDestroyQueryPool(device, target->optical_peel_query, NULL);
    target->optical_peel_query = VK_NULL_HANDLE;
    sulfur_buffer_destroy(target->optical_order);
    target->optical_order = NULL;
    if (target->transmission_target != NULL) {
        sulfur_graphics_target_destroy(target->transmission_target);
        target->transmission_target = NULL;
    }
    if (target->transmission_image != NULL) {
        graphics_texture_cleanup(target->transmission_image);
        target->transmission_image = NULL;
    }
    vkDestroyRenderPass(device, target->transmission_render_pass, NULL);
    target->transmission_render_pass = VK_NULL_HANDLE;
    vkDestroyRenderPass(device, target->resume_render_pass, NULL);
    target->resume_render_pass = VK_NULL_HANDLE;
    graphics_release_depth_image(target, &target->soft_depth_image, &target->soft_depth_memory,
        &target->soft_depth_allocated_size, &target->soft_depth_view);
    target->soft_depth_current = false;
    if (target->render_pass != VK_NULL_HANDLE) {
        vkDestroyRenderPass(device, target->render_pass, NULL);
        target->render_pass = VK_NULL_HANDLE;
    }
    if (target->swapchain != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(device, target->swapchain, NULL);
        target->swapchain = VK_NULL_HANDLE;
    }
}

static VkResult graphics_reclaim_retired(sulfur_graphics_target *target, bool wait, bool device_lost)
{
    VkDevice device = target->context->device->logical;
    struct sulfur_graphics_retired_swapchain **link = &target->retired;
    while (*link != NULL) {
        struct sulfur_graphics_retired_swapchain *retired = *link;
        VkResult result = device_lost ? VK_SUCCESS : graphics_finish_presentations(target->context->device,
            retired->image_count, retired->present_fences, retired->presented, wait);
        if (result == VK_NOT_READY) {
            link = &retired->next;
            continue;
        }
        if (result != VK_SUCCESS) {
            return result;
        }
        *link = retired->next;
        graphics_destroy_present_sync(device, retired->image_count, retired->rendered,
                                      retired->present_fences, retired->presented);
        vkDestroySwapchainKHR(device, retired->swapchain, NULL);
        free(retired);
    }
    return VK_SUCCESS;
}

static sulfur_status graphics_retire_swapchain(sulfur_graphics_target *target)
{
    struct sulfur_graphics_retired_swapchain *retired = calloc(1U, sizeof(*retired));
    if (retired == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    retired->swapchain = target->swapchain;
    retired->rendered = target->rendered;
    retired->present_fences = target->present_fences;
    retired->presented = target->presented;
    retired->image_count = target->image_count;
    retired->next = target->retired;
    target->retired = retired;
    target->swapchain = VK_NULL_HANDLE;
    target->rendered = NULL;
    target->present_fences = NULL;
    target->presented = NULL;
    graphics_destroy_swapchain(target);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status graphics_make_color_pass(sulfur_graphics_target *target,
    bool preserve_depth, bool resume, VkRenderPass *pass)
{
    const VkImageLayout color_layout = target->offscreen ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL :
        VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    const VkAttachmentDescription attachments[2] = {
        {.format = target->format,
         .samples = VK_SAMPLE_COUNT_1_BIT,
         .loadOp = resume ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR,
         .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
         .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
         .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
         .initialLayout = target->offscreen || resume ? color_layout : VK_IMAGE_LAYOUT_UNDEFINED,
         .finalLayout = color_layout},
        {.format = target->depth_format,
         .samples = VK_SAMPLE_COUNT_1_BIT,
         .loadOp = resume ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR,
         .storeOp = preserve_depth ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE,
         .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
         .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
         .initialLayout = resume ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
         .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL},
    };
    const VkAttachmentReference reference = {
        .attachment = 0U,
        .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    };
    const VkAttachmentReference depth_reference = {
        .attachment = 1U,
        .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
    };
    const VkSubpassDescription subpass = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1U,
        .pColorAttachments = &reference,
        .pDepthStencilAttachment = &depth_reference,
    };
    const VkSubpassDependency dependencies[2] = {
        {
            .srcSubpass = VK_SUBPASS_EXTERNAL,
            .dstSubpass = 0U,
            .srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
                            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            .srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT |
                             VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                             VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        },
        {
            .srcSubpass = 0U,
            .dstSubpass = VK_SUBPASS_EXTERNAL,
            .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
        },
    };
    const VkRenderPassCreateInfo pass_info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 2U,
        .pAttachments = attachments,
        .subpassCount = 1U,
        .pSubpasses = &subpass,
        .dependencyCount = 2U,
        .pDependencies = dependencies,
    };
    return sulfur_vk_status(vkCreateRenderPass(target->context->device->logical, &pass_info, NULL, pass));
}

static sulfur_status graphics_make_pipeline(sulfur_graphics_target *target)
{
    VkDevice device = target->context->device->logical;
    VkResult result = VK_SUCCESS;
    if (target->render_pass == VK_NULL_HANDLE) {
        sulfur_status status = graphics_make_color_pass(target, false, false, &target->render_pass);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    const VkPushConstantRange push_range = {
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
        .size = 6U * sizeof(uint32_t),
    };
    const VkPipelineLayoutCreateInfo layout_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1U,
        .pSetLayouts = &target->descriptor_layout,
        .pushConstantRangeCount = 1U,
        .pPushConstantRanges = &push_range,
    };
    result = vkCreatePipelineLayout(device, &layout_info, NULL, &target->pipeline_layout);
    if (result != VK_SUCCESS) {
        return sulfur_vk_status(result);
    }
    const VkShaderModuleCreateInfo vertex_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = sizeof(sulfur_graphics_primitive_vert_spirv),
        .pCode = (const uint32_t *)sulfur_graphics_primitive_vert_spirv,
    };
    const VkShaderModuleCreateInfo fragment_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = sizeof(sulfur_graphics_frag_spirv),
        .pCode = (const uint32_t *)sulfur_graphics_frag_spirv,
    };
    VkShaderModule vertex = VK_NULL_HANDLE;
    VkShaderModule fragment = VK_NULL_HANDLE;
    sulfur_cache_entry *vertex_entry = NULL, *fragment_entry = NULL;
    result = sulfur_device_acquire_shader(target->context->device, &vertex_info, &vertex, &vertex_entry);
    if (result == VK_SUCCESS) {
        result = sulfur_device_acquire_shader(target->context->device, &fragment_info, &fragment, &fragment_entry);
    }
    if (result != VK_SUCCESS) {
        if (vertex != VK_NULL_HANDLE) {
            sulfur_device_release_shader(target->context->device, vertex, vertex_entry);
        }
        return sulfur_vk_status(result);
    }
    const VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment, .pName = "main"},
    };
    const VkPipelineVertexInputStateCreateInfo vertex_input = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
    };
    const VkPipelineInputAssemblyStateCreateInfo assembly = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    const VkPipelineViewportStateCreateInfo viewport = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1U,
        .scissorCount = 1U,
    };
    const VkPipelineRasterizationStateCreateInfo raster = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth = 1.0f,
    };
    const VkPipelineMultisampleStateCreateInfo multisample = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    const VkPipelineDepthStencilStateCreateInfo depth_stencil = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_FALSE,
        .depthWriteEnable = VK_FALSE,
    };
    const VkPipelineColorBlendAttachmentState blend_attachment = {
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
        .blendEnable = VK_TRUE,
        .srcColorBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp = VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .alphaBlendOp = VK_BLEND_OP_ADD,
    };
    const VkPipelineColorBlendStateCreateInfo blend = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1U,
        .pAttachments = &blend_attachment,
    };
    const VkDynamicState states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    const VkPipelineDynamicStateCreateInfo dynamic = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 2U,
        .pDynamicStates = states,
    };
    const VkGraphicsPipelineCreateInfo pipeline_info = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2U,
        .pStages = stages,
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &assembly,
        .pViewportState = &viewport,
        .pRasterizationState = &raster,
        .pMultisampleState = &multisample,
        .pDepthStencilState = &depth_stencil,
        .pColorBlendState = &blend,
        .pDynamicState = &dynamic,
        .layout = target->pipeline_layout,
        .renderPass = target->render_pass,
    };
    result = vkCreateGraphicsPipelines(device, sulfur_device_pipeline_cache(target->context->device), 1U, &pipeline_info,
                                       NULL, &target->pipeline);
    sulfur_device_release_shader(target->context->device, fragment, fragment_entry);
    sulfur_device_release_shader(target->context->device, vertex, vertex_entry);
    return sulfur_vk_status(result);
}

static sulfur_status graphics_make_composite_pipelines(sulfur_graphics_target *target)
{
    if (target->composite_blend_pipeline != VK_NULL_HANDLE &&
        target->composite_replace_pipeline != VK_NULL_HANDLE) {
        return SULFUR_STATUS_SUCCESS;
    }
    VkDevice device = target->context->device->logical;
    if (target->composite_pipeline_layout == VK_NULL_HANDLE) {
        const VkDescriptorSetLayout layouts[3] = {
            target->descriptor_layout,
            target->context->texture_descriptor_layout,
            target->context->texture_descriptor_layout,
        };
        const VkPushConstantRange push_range = {
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
            .offset = 0U,
            .size = 21U * sizeof(uint32_t),
        };
        const VkPipelineLayoutCreateInfo layout_info = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount = 3U,
            .pSetLayouts = layouts,
            .pushConstantRangeCount = 1U,
            .pPushConstantRanges = &push_range,
        };
        VkResult lr = vkCreatePipelineLayout(device, &layout_info, NULL,
                                             &target->composite_pipeline_layout);
        if (lr != VK_SUCCESS) {
            return sulfur_vk_status(lr);
        }
    }
    const VkShaderModuleCreateInfo vertex_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = sizeof(sulfur_graphics_vert_spirv),
        .pCode = (const uint32_t *)sulfur_graphics_vert_spirv,
    };
    const VkShaderModuleCreateInfo fragment_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = sizeof(sulfur_graphics_composite_frag_spirv),
        .pCode = (const uint32_t *)sulfur_graphics_composite_frag_spirv,
    };
    VkShaderModule vertex = VK_NULL_HANDLE;
    VkShaderModule fragment = VK_NULL_HANDLE;
    sulfur_cache_entry *vertex_entry = NULL, *fragment_entry = NULL;
    VkResult result = sulfur_device_acquire_shader(target->context->device, &vertex_info, &vertex, &vertex_entry);
    if (result == VK_SUCCESS) {
        result = sulfur_device_acquire_shader(target->context->device, &fragment_info, &fragment, &fragment_entry);
    }
    if (result != VK_SUCCESS) {
        if (vertex != VK_NULL_HANDLE) {
            sulfur_device_release_shader(target->context->device, vertex, vertex_entry);
        }
        return sulfur_vk_status(result);
    }
    const VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment, .pName = "main"},
    };
    const VkPipelineVertexInputStateCreateInfo vertex_input = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
    };
    const VkPipelineInputAssemblyStateCreateInfo assembly = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    const VkPipelineViewportStateCreateInfo viewport = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1U, .scissorCount = 1U,
    };
    const VkPipelineRasterizationStateCreateInfo raster = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth = 1.0f,
    };
    const VkPipelineMultisampleStateCreateInfo multisample = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    const VkPipelineDepthStencilStateCreateInfo depth_stencil = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_FALSE,
        .depthWriteEnable = VK_FALSE,
    };
    const VkDynamicState states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    const VkPipelineDynamicStateCreateInfo dynamic = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 2U, .pDynamicStates = states,
    };
    for (uint32_t pass = 0U; pass < 2U && result == VK_SUCCESS; ++pass) {
        VkPipeline *dst = pass == 0U ? &target->composite_blend_pipeline
                                     : &target->composite_replace_pipeline;
        if (*dst != VK_NULL_HANDLE) {
            continue;
        }
        const VkPipelineColorBlendAttachmentState blend_attachment = {
            .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                              VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
            .blendEnable = pass == 0U ? VK_TRUE : VK_FALSE,
            .srcColorBlendFactor = VK_BLEND_FACTOR_ONE,
            .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
            .colorBlendOp = VK_BLEND_OP_ADD,
            .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
            .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
            .alphaBlendOp = VK_BLEND_OP_ADD,
        };
        const VkPipelineColorBlendStateCreateInfo blend = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1U, .pAttachments = &blend_attachment,
        };
        const VkGraphicsPipelineCreateInfo pipeline_info = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .stageCount = 2U, .pStages = stages,
            .pVertexInputState = &vertex_input,
            .pInputAssemblyState = &assembly,
            .pViewportState = &viewport,
            .pRasterizationState = &raster,
            .pMultisampleState = &multisample,
            .pDepthStencilState = &depth_stencil,
            .pColorBlendState = &blend,
            .pDynamicState = &dynamic,
            .layout = target->composite_pipeline_layout,
            .renderPass = target->render_pass,
        };
        result = vkCreateGraphicsPipelines(device, sulfur_device_pipeline_cache(target->context->device), 1U,
                                           &pipeline_info, NULL, dst);
    }
    sulfur_device_release_shader(target->context->device, fragment, fragment_entry);
    sulfur_device_release_shader(target->context->device, vertex, vertex_entry);
    return sulfur_vk_status(result);
}

static sulfur_status graphics_create_draw_pipeline(sulfur_graphics_target *target,
    VkPipelineLayout layout, const VkPipelineShaderStageCreateInfo *stages, uint32_t stage_count,
    uint32_t topology, uint32_t state, bool has_normals, uint32_t attribute_count,
    bool normal_only, bool include_normal, bool fog_input, bool shadow, bool replace, VkPipeline *pipeline)
{
    const VkVertexInputBindingDescription bindings[] = {
        {.binding = 0U,.stride = has_normals ? SULFUR_GRAPHICS_VERTEX_STRIDE :
            SULFUR_GRAPHICS_VERTEX_STRIDE_WITHOUT_NORMALS,.inputRate = VK_VERTEX_INPUT_RATE_VERTEX},
        {.binding = 1U,.stride = sizeof(float),.inputRate = VK_VERTEX_INPUT_RATE_VERTEX},
    };
    const VkVertexInputAttributeDescription position = {
        .location = 0U, .binding = 0U, .format = VK_FORMAT_R32G32B32_SFLOAT,
        .offset = SULFUR_GRAPHICS_VERTEX_POSITION_OFFSET,
    };
    const VkVertexInputAttributeDescription fog_depth = {
        .location = 4U, .binding = 1U, .format = VK_FORMAT_R32_SFLOAT,
    };
    const VkVertexInputAttributeDescription attributes[5] = {
        position,
        {.location = 1U, .binding = 0U, .format = VK_FORMAT_R32G32B32A32_SFLOAT,
         .offset = SULFUR_GRAPHICS_VERTEX_COLOR_OFFSET},
        {.location = 2U, .binding = 0U, .format = VK_FORMAT_R32G32_SFLOAT,
         .offset = SULFUR_GRAPHICS_VERTEX_TEXCOORD_OFFSET},
        include_normal ? (VkVertexInputAttributeDescription){.location = 3U, .binding = 0U,
            .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = SULFUR_GRAPHICS_VERTEX_NORMAL_OFFSET} : fog_depth,
        fog_depth,
    };
    const VkVertexInputAttributeDescription normal_attributes[2] = {
        position,
        {.location = 3U, .binding = 0U, .format = VK_FORMAT_R32G32B32_SFLOAT,
         .offset = SULFUR_GRAPHICS_VERTEX_NORMAL_OFFSET},
    };
    const VkPipelineVertexInputStateCreateInfo vertex_input = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = attribute_count == 0U ? 0U : fog_input ? 2U : 1U,
        .pVertexBindingDescriptions = bindings,
        .vertexAttributeDescriptionCount = attribute_count,
        .pVertexAttributeDescriptions = normal_only ? normal_attributes : attributes,
    };
    const VkPipelineViewportStateCreateInfo viewport = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1U, .scissorCount = 1U,
    };
    const VkPipelineRasterizationStateCreateInfo raster = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = ((state >> 2U) & 3U) == SULFUR_GRAPHICS_CULL_FRONT
            ? VK_CULL_MODE_FRONT_BIT : ((state >> 2U) & 3U) == SULFUR_GRAPHICS_CULL_BACK
            ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE,
        .frontFace = (state & 16U) != 0U ? VK_FRONT_FACE_CLOCKWISE
                                           : VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth = 1.0f,
    };
    const bool optical = target->optical_peel_query != VK_NULL_HANDLE;
    const bool depth_chunks = optical && target->depth_format != VK_FORMAT_D32_SFLOAT;
    const VkPipelineDepthStencilStateCreateInfo depth_stencil = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = !depth_chunks && (state & 1U) != 0U,
        .depthWriteEnable = !depth_chunks && (state & 2U) != 0U,
        .depthCompareOp = optical ? VK_COMPARE_OP_GREATER_OR_EQUAL : VK_COMPARE_OP_LESS,
    };
    const VkPipelineMultisampleStateCreateInfo multisample = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    const VkPipelineColorBlendAttachmentState attachment = {
        .blendEnable = depth_chunks || (!replace && !optical),
        .srcColorBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp = depth_chunks ? VK_BLEND_OP_MAX : VK_BLEND_OP_ADD,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .alphaBlendOp = depth_chunks ? VK_BLEND_OP_MAX : VK_BLEND_OP_ADD,
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    const VkPipelineColorBlendStateCreateInfo blend = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = shadow ? 0U : 1U, .pAttachments = shadow ? NULL : &attachment,
    };
    const VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_LINE_WIDTH};
    const VkPipelineDynamicStateCreateInfo dynamic = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = topology == SULFUR_GRAPHICS_LINES || topology == SULFUR_GRAPHICS_LINE_STRIP ? 3U : 2U,
        .pDynamicStates = states,
    };
    const VkPrimitiveTopology topologies[5] = {
        VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
        VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
        VK_PRIMITIVE_TOPOLOGY_LINE_LIST,
        VK_PRIMITIVE_TOPOLOGY_LINE_STRIP,
        VK_PRIMITIVE_TOPOLOGY_POINT_LIST,
    };
    const VkPipelineInputAssemblyStateCreateInfo assembly = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = topologies[topology],
    };
    const VkGraphicsPipelineCreateInfo pipeline_info = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = stage_count, .pStages = stages,
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &assembly,
        .pViewportState = &viewport,
        .pRasterizationState = &raster,
        .pMultisampleState = &multisample,
        .pDepthStencilState = &depth_stencil,
        .pColorBlendState = &blend,
        .pDynamicState = &dynamic,
        .layout = layout,
        .renderPass = target->render_pass,
    };
    return sulfur_vk_status(vkCreateGraphicsPipelines(target->context->device->logical,
        sulfur_device_pipeline_cache(target->context->device), 1U, &pipeline_info, NULL, pipeline));
}

static sulfur_status graphics_make_geometry_pipelines(sulfur_graphics_target *target,
    enum sulfur_graphics_geometry_pipeline kind, uint32_t topology, uint32_t state, bool has_normals)
{
    VkDevice device = target->context->device->logical;
    bool textured = kind == SULFUR_GRAPHICS_PIPELINE_TEXTURE;
    bool normals = kind == SULFUR_GRAPHICS_PIPELINE_NORMAL;
    bool environment = kind == SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_TRADITIONAL ||
                       kind == SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR ||
                       kind == SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_TEXTURE_LAYERS ||
                       kind == SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_OPTICAL_MAPS ||
                       kind == SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_OPTICAL_COMPACT ||
                       kind == SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_OPTICAL_MINIMAL ||
                       kind == SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_PACKED;
    bool traditional = environment || kind == SULFUR_GRAPHICS_PIPELINE_MATERIAL_TRADITIONAL ||
                       kind == SULFUR_GRAPHICS_PIPELINE_SPATIAL_LIGHTING ||
                       kind == SULFUR_GRAPHICS_PIPELINE_MATERIAL_TRADITIONAL_BASIC ||
                       kind == SULFUR_GRAPHICS_PIPELINE_SPATIAL_LIGHTING_BASIC ||
                       kind == SULFUR_GRAPHICS_PIPELINE_PBR_TEXTURE_LAYERS ||
                       kind == SULFUR_GRAPHICS_PIPELINE_PBR_OPTICAL_MAPS ||
                       kind == SULFUR_GRAPHICS_PIPELINE_PBR_OPTICAL_COMPACT ||
                       kind == SULFUR_GRAPHICS_PIPELINE_PBR_PACKED;
    bool opaque_shadow = kind == SULFUR_GRAPHICS_PIPELINE_SHADOW_OPAQUE;
    bool shadow = opaque_shadow || kind == SULFUR_GRAPHICS_PIPELINE_SHADOW;
    bool material = traditional || kind == SULFUR_GRAPHICS_PIPELINE_SHADOW || kind == SULFUR_GRAPHICS_PIPELINE_MATERIAL_UNLIT;
    VkPipelineLayout *pipeline_layout = &target->geometry_pipeline_layouts[kind];
    VkPipeline *pipeline = &target->geometry_pipelines[kind][topology][state][has_normals];
    if (*pipeline != VK_NULL_HANDLE) {
        return SULFUR_STATUS_SUCCESS;
    }
    const VkPushConstantRange push_range = {
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
        .size = material || shadow ? sizeof(struct graphics_material_push) :
            normals ? sizeof(struct graphics_normal_push) :
            (textured ? 32U : 25U) * sizeof(uint32_t),
    };
    const enum graphics_material_layout material_layouts[] = {
        [SULFUR_GRAPHICS_PIPELINE_PBR_TEXTURE_LAYERS] = GRAPHICS_MATERIAL_LAYERS,
        [SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_TEXTURE_LAYERS] = GRAPHICS_MATERIAL_LAYERS,
        [SULFUR_GRAPHICS_PIPELINE_PBR_OPTICAL_MAPS] = GRAPHICS_MATERIAL_FULL,
        [SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_OPTICAL_MAPS] = GRAPHICS_MATERIAL_FULL,
        [SULFUR_GRAPHICS_PIPELINE_PBR_OPTICAL_COMPACT] = GRAPHICS_MATERIAL_OPTICAL,
        [SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_OPTICAL_COMPACT] = GRAPHICS_MATERIAL_OPTICAL,
        [SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_OPTICAL_MINIMAL] = GRAPHICS_MATERIAL_OPTICAL_MINIMAL,
        [SULFUR_GRAPHICS_PIPELINE_PBR_PACKED] = GRAPHICS_MATERIAL_PACKED,
        [SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_PACKED] = GRAPHICS_MATERIAL_PACKED,
        [SULFUR_GRAPHICS_GEOMETRY_PIPELINE_COUNT - 1] = GRAPHICS_MATERIAL_BASE,
    };
    const VkDescriptorSetLayout sets[] = {
        material ? target->context->material_descriptor_layout[material_layouts[kind]] : target->context->texture_descriptor_layout,
        environment ? sulfur_graphics_environment_layout(target->context) : VK_NULL_HANDLE,
    };
    const VkPipelineLayoutCreateInfo layout_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pushConstantRangeCount = 1U,
        .pPushConstantRanges = &push_range,
        .setLayoutCount = environment ? 2U : textured || material ? 1U : 0U,
        .pSetLayouts = sets,
    };
    VkResult result = VK_SUCCESS;
    if (*pipeline_layout == VK_NULL_HANDLE) {
        result = vkCreatePipelineLayout(device, &layout_info, NULL, pipeline_layout);
        if (result != VK_SUCCESS) {
            return sulfur_vk_status(result);
        }
    }
    static const struct {
        const unsigned char *vertex;
        size_t vertex_size;
        const unsigned char *fragment;
        size_t fragment_size;
    } shaders[] = {
        [SULFUR_GRAPHICS_PIPELINE_UNLIT] = {
            sulfur_graphics_geometry_vert_spirv, sizeof(sulfur_graphics_geometry_vert_spirv),
            sulfur_graphics_geometry_frag_spirv, sizeof(sulfur_graphics_geometry_frag_spirv),
        },
        [SULFUR_GRAPHICS_PIPELINE_TEXTURE] = {
            sulfur_graphics_texture_vert_spirv, sizeof(sulfur_graphics_texture_vert_spirv),
            sulfur_graphics_texture_frag_spirv, sizeof(sulfur_graphics_texture_frag_spirv),
        },
        [SULFUR_GRAPHICS_PIPELINE_NORMAL] = {
            sulfur_graphics_normal_vert_spirv, sizeof(sulfur_graphics_normal_vert_spirv),
            sulfur_graphics_normal_frag_spirv, sizeof(sulfur_graphics_normal_frag_spirv),
        },
        [SULFUR_GRAPHICS_PIPELINE_MATERIAL_UNLIT] = {
            sulfur_graphics_material_unlit_vert_spirv, sizeof(sulfur_graphics_material_unlit_vert_spirv),
            sulfur_graphics_material_unlit_frag_spirv, sizeof(sulfur_graphics_material_unlit_frag_spirv),
        },
        [SULFUR_GRAPHICS_PIPELINE_MATERIAL_TRADITIONAL] = {
            sulfur_graphics_material_traditional_vert_spirv, sizeof(sulfur_graphics_material_traditional_vert_spirv),
            sulfur_graphics_material_traditional_frag_spirv, sizeof(sulfur_graphics_material_traditional_frag_spirv),
        },
        [SULFUR_GRAPHICS_PIPELINE_SPATIAL_LIGHTING] = {
            sulfur_graphics_material_lighting_vert_spirv, sizeof(sulfur_graphics_material_lighting_vert_spirv),
            sulfur_graphics_material_lighting_frag_spirv, sizeof(sulfur_graphics_material_lighting_frag_spirv),
        },
        [SULFUR_GRAPHICS_PIPELINE_MATERIAL_TRADITIONAL_BASIC] = {
            sulfur_graphics_material_traditional_vert_spirv, sizeof(sulfur_graphics_material_traditional_vert_spirv),
            sulfur_graphics_material_traditional_basic_frag_spirv, sizeof(sulfur_graphics_material_traditional_basic_frag_spirv),
        },
        [SULFUR_GRAPHICS_PIPELINE_SPATIAL_LIGHTING_BASIC] = {
            sulfur_graphics_material_lighting_vert_spirv, sizeof(sulfur_graphics_material_lighting_vert_spirv),
            sulfur_graphics_material_lighting_basic_frag_spirv, sizeof(sulfur_graphics_material_lighting_basic_frag_spirv),
        },
        [SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_TRADITIONAL] = {
            sulfur_graphics_material_traditional_vert_spirv, sizeof(sulfur_graphics_material_traditional_vert_spirv),
            sulfur_graphics_material_environment_traditional_frag_spirv,
            sizeof(sulfur_graphics_material_environment_traditional_frag_spirv),
        },
        [SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR] = {
            sulfur_graphics_material_lighting_vert_spirv, sizeof(sulfur_graphics_material_lighting_vert_spirv),
            sulfur_graphics_material_environment_lighting_frag_spirv,
            sizeof(sulfur_graphics_material_environment_lighting_frag_spirv),
        },
        [SULFUR_GRAPHICS_PIPELINE_PBR_TEXTURE_LAYERS] = {
            sulfur_graphics_material_lighting_layers_vert_spirv, sizeof(sulfur_graphics_material_lighting_layers_vert_spirv),
            sulfur_graphics_material_lighting_layers_frag_spirv, sizeof(sulfur_graphics_material_lighting_layers_frag_spirv),
        },
        [SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_TEXTURE_LAYERS] = {
            sulfur_graphics_material_lighting_layers_vert_spirv, sizeof(sulfur_graphics_material_lighting_layers_vert_spirv),
            sulfur_graphics_material_environment_lighting_layers_frag_spirv,
            sizeof(sulfur_graphics_material_environment_lighting_layers_frag_spirv),
        },
        [SULFUR_GRAPHICS_PIPELINE_PBR_OPTICAL_MAPS] = {
            sulfur_graphics_material_lighting_optical_vert_spirv, sizeof(sulfur_graphics_material_lighting_optical_vert_spirv),
            sulfur_graphics_material_lighting_optical_frag_spirv, sizeof(sulfur_graphics_material_lighting_optical_frag_spirv),
        },
        [SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_OPTICAL_MAPS] = {
            sulfur_graphics_material_lighting_optical_vert_spirv, sizeof(sulfur_graphics_material_lighting_optical_vert_spirv),
            sulfur_graphics_material_environment_lighting_optical_frag_spirv,
            sizeof(sulfur_graphics_material_environment_lighting_optical_frag_spirv),
        },
        [SULFUR_GRAPHICS_PIPELINE_PBR_OPTICAL_COMPACT] = {
            sulfur_graphics_material_lighting_optical_compact_vert_spirv, sizeof(sulfur_graphics_material_lighting_optical_compact_vert_spirv),
            sulfur_graphics_material_lighting_optical_compact_frag_spirv, sizeof(sulfur_graphics_material_lighting_optical_compact_frag_spirv),
        },
        [SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_OPTICAL_COMPACT] = {
            sulfur_graphics_material_lighting_optical_compact_vert_spirv, sizeof(sulfur_graphics_material_lighting_optical_compact_vert_spirv),
            sulfur_graphics_material_environment_lighting_optical_compact_frag_spirv,
            sizeof(sulfur_graphics_material_environment_lighting_optical_compact_frag_spirv),
        },
        [SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_OPTICAL_MINIMAL] = {
            sulfur_graphics_material_lighting_optical_compact_vert_spirv, sizeof(sulfur_graphics_material_lighting_optical_compact_vert_spirv),
            sulfur_graphics_material_environment_lighting_optical_minimal_frag_spirv,
            sizeof(sulfur_graphics_material_environment_lighting_optical_minimal_frag_spirv),
        },
        [SULFUR_GRAPHICS_PIPELINE_PBR_PACKED] = {
            sulfur_graphics_material_lighting_packed_vert_spirv, sizeof(sulfur_graphics_material_lighting_packed_vert_spirv),
            sulfur_graphics_material_lighting_packed_frag_spirv, sizeof(sulfur_graphics_material_lighting_packed_frag_spirv),
        },
        [SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_PACKED] = {
            sulfur_graphics_material_lighting_packed_vert_spirv, sizeof(sulfur_graphics_material_lighting_packed_vert_spirv),
            sulfur_graphics_material_environment_lighting_packed_frag_spirv,
            sizeof(sulfur_graphics_material_environment_lighting_packed_frag_spirv),
        },
        [SULFUR_GRAPHICS_PIPELINE_SHADOW] = {
            sulfur_graphics_material_shadow_vert_spirv, sizeof(sulfur_graphics_material_shadow_vert_spirv),
            sulfur_graphics_material_shadow_frag_spirv, sizeof(sulfur_graphics_material_shadow_frag_spirv),
        },
        [SULFUR_GRAPHICS_PIPELINE_SHADOW_OPAQUE] = {
            sulfur_graphics_material_shadow_opaque_vert_spirv, sizeof(sulfur_graphics_material_shadow_opaque_vert_spirv), NULL, 0U,
        },
    };
    const VkShaderModuleCreateInfo vertex_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = shaders[kind].vertex_size,
        .pCode = (const uint32_t *)shaders[kind].vertex,
    };
    const VkShaderModuleCreateInfo fragment_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = shaders[kind].fragment_size,
        .pCode = (const uint32_t *)shaders[kind].fragment,
    };
    VkShaderModule vertex = VK_NULL_HANDLE;
    VkShaderModule fragment = VK_NULL_HANDLE;
    sulfur_cache_entry *vertex_entry = NULL, *fragment_entry = NULL;
    result = sulfur_device_acquire_shader(target->context->device, &vertex_info, &vertex, &vertex_entry);
    if (result == VK_SUCCESS && !opaque_shadow) {
        result = sulfur_device_acquire_shader(target->context->device, &fragment_info, &fragment, &fragment_entry);
    }
    if (result != VK_SUCCESS) {
        if (vertex != VK_NULL_HANDLE) {
            sulfur_device_release_shader(target->context->device, vertex, vertex_entry);
        }
        return sulfur_vk_status(result);
    }
    const VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment, .pName = "main"},
    };
    sulfur_status status = graphics_create_draw_pipeline(target, *pipeline_layout, stages,
        opaque_shadow ? 1U : 2U, topology, state, has_normals,
        opaque_shadow ? 1U : traditional ? 5U : material && !shadow ? 4U : textured || shadow ? 3U : 2U,
        normals, traditional, material && !shadow, shadow, false, pipeline);
    sulfur_device_release_shader(target->context->device, fragment, fragment_entry);
    sulfur_device_release_shader(target->context->device, vertex, vertex_entry);
    return status;
}

struct graphics_shader_pipeline {
    struct graphics_shader_pipeline *next;
    VkPipeline handle;
    VkFormat color, depth;
    sulfur_graphics_topology topology;
    uint32_t state;
    bool normals, offscreen;
};

struct sulfur_graphics_shader {
    sulfur_graphics_context *context;
    sulfur_graphics_shader_kind kind;
    VkShaderModule vertex, fragment;
    sulfur_cache_entry *vertex_module, *fragment_module;
    VkPipelineLayout layout;
    char *vertex_entry, *fragment_entry;
    struct graphics_shader_pipeline *pipelines;
    uint32_t texture_count;
    size_t references;
    VkDescriptorSetLayout buffer_layout;
    VkDescriptorPool buffer_pool;
    VkDescriptorSet buffer_set;
    sulfur_buffer **buffers;
    uint32_t buffer_count;
    sulfur_compute_program *compute;
    sulfur_compute_pipeline *resident;
    sulfur_compute_pipeline *placed;
    sulfur_compute_execution *execution;
    uint64_t batched_submission;
    sulfur_graphics_shader_image_layout image_layouts[SULFUR_GRAPHICS_SHADER_TEXTURES];
    sulfur_graphics_texture *active_images[SULFUR_GRAPHICS_SHADER_TEXTURES];
    uint32_t image_count;
};

struct graphics_shader_push {
    sulfur_mat4f transform;
    float color[4], viewport[4], parameters[4];
    uint32_t metadata[4];
};

static_assert(sizeof(struct graphics_shader_push) == 128U);

static void graphics_shader_free(sulfur_graphics_shader *shader)
{
    if (shader->compute != NULL) {
        if (shader->resident != NULL) {
            (void)sulfur_compute_pipeline_destroy(shader->resident);
        }
        if (shader->placed != NULL) {
            (void)sulfur_compute_pipeline_destroy(shader->placed);
        }
        (void)sulfur_compute_program_destroy(shader->compute);
    }
    VkDevice device = shader->context->device->logical;
    while (shader->pipelines != NULL) {
        struct graphics_shader_pipeline *pipeline = shader->pipelines;
        shader->pipelines = pipeline->next;
        vkDestroyPipeline(device, pipeline->handle, NULL);
        free(pipeline);
    }
    vkDestroyPipelineLayout(device, shader->layout, NULL);
    vkDestroyDescriptorPool(device, shader->buffer_pool, NULL);
    vkDestroyDescriptorSetLayout(device, shader->buffer_layout, NULL);
    for (uint32_t i = 0; i < shader->buffer_count; ++i) {
        sulfur_buffer_release_graphics(shader->buffers[i]);
    }
    free(shader->buffers);
    sulfur_device_release_shader(shader->context->device, shader->fragment, shader->fragment_module);
    sulfur_device_release_shader(shader->context->device, shader->vertex, shader->vertex_module);
    free(shader->fragment_entry);
    free(shader->vertex_entry);
    free(shader);
}

static sulfur_status graphics_shader_module(sulfur_device *device, sulfur_graphics_spirv source,
    uint32_t model, VkShaderModule *module, sulfur_cache_entry **lease, char **entry)
{
    if (source.bytes == NULL || source.size < 5U * sizeof(uint32_t) || source.size % sizeof(uint32_t) != 0U) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    const char *name = source.entry_point != NULL ? source.entry_point : "main";
    uint32_t *words = malloc(source.size);
    if (words == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(words, source.bytes, source.size);
    sulfur_status status = SULFUR_STATUS_INVALID_PROGRAM;
    if (sulfur_spirv_find_entry(words, source.size / sizeof(*words), model, name) != 0U) {
        *entry = strdup(name);
        status = SULFUR_STATUS_ALLOCATION_FAILED;
        if (*entry != NULL) {
            const VkShaderModuleCreateInfo info = {
                .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = source.size, .pCode = words,
            };
            status = sulfur_vk_status(sulfur_device_acquire_shader(device, &info, module, lease));
        }
    }
    free(words);
    return status;
}

static sulfur_status graphics_shader_allocate_bindings(sulfur_graphics_shader *shader,
    const VkDescriptorSetLayoutBinding *layout, uint32_t count, const VkDescriptorPoolSize sizes[2])
{
    VkDevice device = shader->context->device->logical;
    const VkDescriptorSetLayoutCreateInfo info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = count, .pBindings = layout};
    VkResult result = vkCreateDescriptorSetLayout(device, &info, NULL, &shader->buffer_layout);
    if (result == VK_SUCCESS) {
        const VkDescriptorPoolCreateInfo pool = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1U,
            .poolSizeCount = sizes[0].descriptorCount != 0U && sizes[1].descriptorCount != 0U ? 2U : 1U,
            .pPoolSizes = sizes + (sizes[0].descriptorCount == 0U ? 1U : 0U)};
        result = vkCreateDescriptorPool(device, &pool, NULL, &shader->buffer_pool);
    }
    if (result == VK_SUCCESS) {
        const VkDescriptorSetAllocateInfo set = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = shader->buffer_pool, .descriptorSetCount = 1U, .pSetLayouts = &shader->buffer_layout};
        result = vkAllocateDescriptorSets(device, &set, &shader->buffer_set);
    }
    return sulfur_vk_status(result);
}

static sulfur_status graphics_shader_bind_buffers(sulfur_graphics_shader *shader,
    const sulfur_graphics_shader_buffer_binding *bindings, uint32_t count)
{
    sulfur_device *device = shader->context->device;
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(device->physical, &properties);
    const VkPhysicalDeviceLimits *limits = &properties.limits;
    if (shader->texture_count >= limits->maxBoundDescriptorSets ||
        count > limits->maxPerStageResources - shader->texture_count) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    VkDescriptorSetLayoutBinding *layout = calloc(count, sizeof(*layout));
    VkDescriptorBufferInfo *buffers = calloc(count, sizeof(*buffers));
    VkWriteDescriptorSet *writes = calloc(count, sizeof(*writes));
    shader->buffers = calloc(count, sizeof(*shader->buffers));
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (layout == NULL || buffers == NULL || writes == NULL || shader->buffers == NULL) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    VkDescriptorPoolSize types[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 0U}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 0U}};
    for (uint32_t i = 0; status == SULFUR_STATUS_SUCCESS && i < count; ++i) {
        const sulfur_graphics_shader_buffer_binding *binding = &bindings[i];
        sulfur_buffer *buffer = binding->buffer;
        bool storage = binding->usage == SULFUR_BUFFER_STORAGE;
        if (buffer == NULL || (!storage && binding->usage != SULFUR_BUFFER_UNIFORM) ||
            (buffer->usage & binding->usage) == 0U) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        for (uint32_t j = 0; j < i; ++j) {
            if (bindings[j].binding == binding->binding) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
                break;
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        if (!sulfur_device_shares_queue(buffer->device, device)) {
            status = SULFUR_STATUS_UNSUPPORTED;
            break;
        }
        VkDeviceSize alignment = storage ? limits->minStorageBufferOffsetAlignment : limits->minUniformBufferOffsetAlignment;
        VkDeviceSize range = storage ? limits->maxStorageBufferRange : limits->maxUniformBufferRange;
        if (binding->offset % alignment != 0 || binding->size > range ||
            !sulfur_buffer_range_valid(buffer->size, binding->offset, binding->size)) {
            status = SULFUR_STATUS_INVALID_RANGE;
            break;
        }
        status = sulfur_buffer_retain_graphics(buffer);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        shader->buffers[shader->buffer_count++] = buffer;
        ++types[storage].descriptorCount;
        layout[i] = (VkDescriptorSetLayoutBinding){.binding = binding->binding, .descriptorCount = 1U,
            .descriptorType = types[storage].type, .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT};
        buffers[i] = (VkDescriptorBufferInfo){buffer->handle, binding->offset, binding->size};
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        (types[0].descriptorCount > limits->maxPerStageDescriptorUniformBuffers ||
         types[0].descriptorCount > limits->maxDescriptorSetUniformBuffers ||
         types[1].descriptorCount > limits->maxPerStageDescriptorStorageBuffers ||
         types[1].descriptorCount > limits->maxDescriptorSetStorageBuffers)) {
        status = SULFUR_STATUS_UNSUPPORTED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = graphics_shader_allocate_bindings(shader, layout, count, types);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t i = 0; i < count; ++i) {
            writes[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = shader->buffer_set,
                .dstBinding = layout[i].binding, .descriptorCount = 1U, .descriptorType = layout[i].descriptorType,
                .pBufferInfo = &buffers[i]};
        }
        vkUpdateDescriptorSets(device->logical, count, writes, 0U, NULL);
    }
    free(writes);
    free(buffers);
    free(layout);
    return status;
}

sulfur_status sulfur_graphics_shader_create_with_buffers(sulfur_graphics_context *context,
    const sulfur_graphics_shader_description *desc, const sulfur_graphics_shader_buffer_binding *bindings,
    uint32_t binding_count, sulfur_graphics_shader **shader)
{
    if (shader == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *shader = NULL;
    if (context == NULL || context->device == NULL || desc == NULL ||
        context->shader_count == UINT32_MAX || desc->kind < SULFUR_GRAPHICS_SHADER_GEOMETRY ||
        desc->kind > SULFUR_GRAPHICS_SHADER_POST_PROCESS ||
        desc->texture_count > SULFUR_GRAPHICS_SHADER_TEXTURES || (binding_count != 0U && bindings == NULL) ||
        (desc->vertex.bytes == NULL && desc->vertex.size != 0U) ||
        (desc->texture_count != 0U && context->texture_descriptor_layout == VK_NULL_HANDLE)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_graphics_shader *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->context = context;
    created->kind = desc->kind;
    created->texture_count = desc->texture_count;
    VkDevice device = context->device->logical;
    sulfur_graphics_spirv vertex = desc->vertex;
    if (vertex.bytes == NULL) {
        vertex = desc->kind == SULFUR_GRAPHICS_SHADER_GEOMETRY
            ? (sulfur_graphics_spirv){sulfur_graphics_custom_draw_vert_spirv, sizeof(sulfur_graphics_custom_draw_vert_spirv), NULL}
            : (sulfur_graphics_spirv){sulfur_graphics_custom_post_vert_spirv, sizeof(sulfur_graphics_custom_post_vert_spirv), NULL};
    }
    sulfur_status status = graphics_shader_module(context->device, vertex, 0U, &created->vertex,
        &created->vertex_module, &created->vertex_entry);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = graphics_shader_module(context->device, desc->fragment, 4U, &created->fragment,
            &created->fragment_module, &created->fragment_entry);
    }
    if (status == SULFUR_STATUS_SUCCESS && binding_count != 0U) {
        status = graphics_shader_bind_buffers(created, bindings, binding_count);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        VkDescriptorSetLayout sets[SULFUR_GRAPHICS_SHADER_TEXTURES + 1];
        for (uint32_t i = 0U; i < desc->texture_count; ++i) {
            sets[i] = context->texture_descriptor_layout;
        }
        if (binding_count != 0U) {
            sets[desc->texture_count] = created->buffer_layout;
        }
        const VkPushConstantRange push = {
            .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            .size = sizeof(struct graphics_shader_push),
        };
        const VkPipelineLayoutCreateInfo info = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount = desc->texture_count + (binding_count != 0U ? 1U : 0U), .pSetLayouts = sets,
            .pushConstantRangeCount = 1U, .pPushConstantRanges = &push,
        };
        status = sulfur_vk_status(vkCreatePipelineLayout(device, &info, NULL, &created->layout));
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        graphics_shader_free(created);
        return status;
    }
    ++context->shader_count;
    *shader = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_shader_create(sulfur_graphics_context *context,
    const sulfur_graphics_shader_description *desc, sulfur_graphics_shader **shader)
{
    return sulfur_graphics_shader_create_with_buffers(context, desc, NULL, 0U, shader);
}

static sulfur_status compute_shader_bind_images(sulfur_graphics_shader *shader,
    const sulfur_graphics_shader_image_layout *images, uint32_t count)
{
    VkDescriptorSetLayoutBinding layout[SULFUR_GRAPHICS_SHADER_TEXTURES];
    VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 0U},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 0U}};
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_graphics_shader_image_layout *image = &images[i];
        if (image->access < SULFUR_GRAPHICS_SHADER_READ || image->access > SULFUR_GRAPHICS_SHADER_READ_WRITE ||
            (!image->storage && image->access != SULFUR_GRAPHICS_SHADER_READ)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        for (uint32_t j = 0; j < i; ++j) {
            if (images[j].binding == image->binding) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        ++sizes[image->storage].descriptorCount;
        layout[i] = (VkDescriptorSetLayoutBinding){.binding = image->binding,
            .descriptorType = sizes[image->storage].type, .descriptorCount = 1U, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT};
    }
    sulfur_device *device = shader->context->device;
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(device->physical, &properties);
    const VkPhysicalDeviceLimits *limits = &properties.limits;
    if (sizes[0].descriptorCount > limits->maxPerStageDescriptorSampledImages ||
        sizes[0].descriptorCount > limits->maxPerStageDescriptorSamplers ||
        sizes[1].descriptorCount > limits->maxPerStageDescriptorStorageImages ||
        shader->compute->binding_count > limits->maxPerStageResources - count) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_status status = graphics_shader_allocate_bindings(shader, layout, count, sizes);
    if (status == SULFUR_STATUS_SUCCESS) {
        memcpy(shader->image_layouts, images, count * sizeof(*images));
        shader->image_count = count;
    }
    return status;
}

sulfur_status sulfur_graphics_compute_shader_create(sulfur_graphics_context *context,
    const sulfur_graphics_compute_shader_description *desc, sulfur_graphics_shader **shader)
{
    if (shader == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *shader = NULL;
    if (context == NULL || context->device == NULL || context->shader_count == UINT32_MAX ||
        desc == NULL || (desc->buffer_count != 0U && desc->buffers == NULL) ||
        (desc->image_count != 0U && desc->images == NULL) || desc->image_count > SULFUR_GRAPHICS_SHADER_TEXTURES) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_compute_binding_description *bindings = NULL;
    if (desc->buffer_count != 0U) {
        bindings = calloc(desc->buffer_count, sizeof(*bindings));
        if (bindings == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    for (size_t i = 0; i < desc->buffer_count; ++i) {
        const sulfur_graphics_shader_buffer_layout *buffer = &desc->buffers[i];
        if ((buffer->usage != SULFUR_BUFFER_STORAGE && buffer->usage != SULFUR_BUFFER_UNIFORM) ||
            buffer->access < SULFUR_GRAPHICS_SHADER_READ || buffer->access > SULFUR_GRAPHICS_SHADER_READ_WRITE) {
            free(bindings);
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        bindings[i] = (sulfur_compute_binding_description){.binding = buffer->binding,
            .kind = buffer->usage == SULFUR_BUFFER_STORAGE ? SULFUR_COMPUTE_STORAGE_BUFFER : SULFUR_COMPUTE_UNIFORM_BUFFER,
            .access = (sulfur_compute_access)buffer->access};
    }
    sulfur_graphics_shader *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        free(bindings);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->context = context;
    created->kind = SULFUR_GRAPHICS_SHADER_COMPUTE;
    sulfur_compute_program_description program = {.spirv = desc->shader.bytes, .spirv_size = desc->shader.size,
        .entry_point = desc->shader.entry_point != NULL ? desc->shader.entry_point : "main",
        .bindings = bindings, .binding_count = desc->buffer_count,
        .push_constant_size = desc->push_constant_size, .shared_memory_bytes = desc->shared_memory_bytes,
        .required_features = desc->requirements};
    memcpy(program.local_size, desc->workgroup_size, sizeof program.local_size);
    sulfur_status status = sulfur_compute_program_create(&program, &created->compute);
    free(bindings);
    if (status == SULFUR_STATUS_SUCCESS && desc->image_count != 0U) {
        status = compute_shader_bind_images(created, desc->images, desc->image_count);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_compute_prepare_with_images(created->compute, context->device, created->buffer_layout,
            &created->resident);
        if (status == SULFUR_STATUS_UNSUPPORTED && desc->image_count == 0U) {
            status = sulfur_compute_prepare(created->compute, &created->placed);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        graphics_shader_free(created);
        return status;
    }
    ++context->shader_count;
    *shader = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_shader_wait(sulfur_graphics_shader *shader)
{
    if (shader == NULL || shader->kind != SULFUR_GRAPHICS_SHADER_COMPUTE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (shader->execution == NULL) {
        if (shader->batched_submission != 0U && shader->context->active_shader != NULL &&
            shader->context->active_shader != shader &&
            shader->context->active_shader->batched_submission == shader->batched_submission) {
            return sulfur_graphics_shader_wait(shader->context->active_shader);
        }
        shader->batched_submission = 0U;
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = sulfur_compute_execution_destroy(shader->execution);
    shader->execution = NULL;
    shader->batched_submission = 0U;
    shader->context->active_shader = NULL;
    for (uint32_t i = 0; i < shader->image_count; ++i) {
        sulfur_graphics_texture *texture = shader->active_images[i];
        shader->active_images[i] = NULL;
        if ((shader->image_layouts[i].access & SULFUR_GRAPHICS_SHADER_WRITE) != 0U) {
            texture->initialized = status == SULFUR_STATUS_SUCCESS;
            texture->revision = ++shader->context->resource_revision;
            graphics_texture_invalidate(texture);
        }
        graphics_release_texture_reference(texture);
    }
    return status;
}

static sulfur_status dispatch_shader_images(sulfur_graphics_shader *shader, const sulfur_compute_dispatch *work,
    const sulfur_graphics_shader_image_binding *bindings)
{
    VkDescriptorImageInfo infos[SULFUR_GRAPHICS_SHADER_TEXTURES];
    VkWriteDescriptorSet writes[SULFUR_GRAPHICS_SHADER_TEXTURES];
    VkImageMemoryBarrier before[SULFUR_GRAPHICS_SHADER_TEXTURES];
    VkImageMemoryBarrier after[SULFUR_GRAPHICS_SHADER_TEXTURES];
    sulfur_graphics_texture *textures[SULFUR_GRAPHICS_SHADER_TEXTURES];
    uint32_t transitions = 0;
    for (uint32_t i = 0; i < shader->image_count; ++i) {
        const sulfur_graphics_shader_image_layout *layout = &shader->image_layouts[i];
        const sulfur_graphics_shader_image_binding *binding = NULL;
        for (uint32_t j = 0; j < shader->image_count; ++j) {
            if (bindings[j].binding == layout->binding) {
                binding = &bindings[j];
                break;
            }
        }
        if (binding == NULL || binding->texture == NULL || binding->filter < SULFUR_GRAPHICS_FILTER_NEAREST ||
            binding->filter > SULFUR_GRAPHICS_FILTER_LINEAR) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        sulfur_graphics_texture *texture = binding->texture;
        if (texture->context != shader->context || texture->release_pending || texture->shadow ||
            (layout->storage && !texture->shader_storage) ||
            ((layout->access & SULFUR_GRAPHICS_SHADER_READ) != 0U && !texture->initialized)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (texture->frame_references > UINT32_MAX - SULFUR_GRAPHICS_SHADER_TEXTURES ||
            (texture->owner_target != NULL && texture->owner_target->frame_active)) {
            return SULFUR_STATUS_RESOURCE_BUSY;
        }
        for (uint32_t j = 0; j < i; ++j) {
            if (textures[j] == texture && (layout->storage || shader->image_layouts[j].storage)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        textures[i] = texture;
        VkImageLayout state = layout->storage ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        infos[i] = (VkDescriptorImageInfo){.sampler = layout->storage ? VK_NULL_HANDLE : texture->samplers[binding->filter],
            .imageView = texture->view, .imageLayout = state};
        writes[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = shader->buffer_set,
            .dstBinding = layout->binding, .descriptorCount = 1U, .pImageInfo = &infos[i],
            .descriptorType = layout->storage ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER};
        if (layout->storage) {
            const VkAccessFlags access = ((layout->access & SULFUR_GRAPHICS_SHADER_READ) != 0U ? VK_ACCESS_SHADER_READ_BIT : 0U) |
                ((layout->access & SULFUR_GRAPHICS_SHADER_WRITE) != 0U ? VK_ACCESS_SHADER_WRITE_BIT : 0U);
            const VkImageMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                .image = texture->image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U},
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED};
            before[transitions] = barrier;
            before[transitions].srcAccessMask = texture->initialized ? VK_ACCESS_MEMORY_WRITE_BIT : 0U;
            before[transitions].dstAccessMask = access;
            before[transitions].oldLayout = texture->initialized ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
            before[transitions].newLayout = state;
            after[transitions] = barrier;
            after[transitions].srcAccessMask = access;
            after[transitions].dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            after[transitions].oldLayout = state;
            after[transitions++].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
    }
    vkUpdateDescriptorSets(shader->context->device->logical, shader->image_count, writes, 0U, NULL);
    const sulfur_compute_images images = {shader->buffer_set, before, after, transitions};
    sulfur_status status = sulfur_compute_submit_with_images(shader->resident, work, &images, &shader->execution);
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t i = 0; i < shader->image_count; ++i) {
            ++textures[i]->frame_references;
            shader->active_images[i] = textures[i];
            if ((shader->image_layouts[i].access & SULFUR_GRAPHICS_SHADER_WRITE) != 0U) {
                textures[i]->initialized = true;
            }
        }
    }
    return status;
}

sulfur_status sulfur_graphics_shader_dispatch_compute(sulfur_graphics_shader *shader,
    const sulfur_graphics_shader_dispatch *dispatch)
{
    if (shader == NULL || shader->kind != SULFUR_GRAPHICS_SHADER_COMPUTE || dispatch == NULL ||
        dispatch->buffer_count != shader->compute->binding_count ||
        (dispatch->buffer_count != 0U && dispatch->buffers == NULL) || dispatch->image_count != shader->image_count ||
        (dispatch->image_count != 0U && dispatch->images == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_graphics_context *context = shader->context;
    sulfur_status status = sulfur_graphics_flush_shader_work(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_compute_buffer_binding *bindings = NULL;
    if (dispatch->buffer_count != 0U) {
        bindings = calloc(dispatch->buffer_count, sizeof(*bindings));
        if (bindings == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    bool resident = shader->resident != NULL;
    for (size_t i = 0; i < dispatch->buffer_count; ++i) {
        const sulfur_graphics_shader_buffer_binding *binding = &dispatch->buffers[i];
        if (binding->buffer == NULL) {
            free(bindings);
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        resident &= sulfur_device_shares_queue(binding->buffer->device, context->device);
        bindings[i] = (sulfur_compute_buffer_binding){binding->binding, binding->buffer, binding->offset, binding->size};
    }
    sulfur_compute_dispatch work = {.bindings = bindings, .binding_count = dispatch->buffer_count,
        .push_constants = dispatch->push_constants, .push_constant_size = dispatch->push_constant_size};
    memcpy(work.workgroups, dispatch->workgroup_count, sizeof work.workgroups);
    if (!resident && shader->image_count != 0U) {
        status = SULFUR_STATUS_UNSUPPORTED;
    } else if (!resident && shader->placed == NULL) {
        status = sulfur_compute_prepare(shader->compute, &shader->placed);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        if (resident) {
            status = shader->image_count == 0U ? sulfur_compute_submit(shader->resident, &work, &shader->execution)
                : dispatch_shader_images(shader, &work, dispatch->images);
            if (status == SULFUR_STATUS_SUCCESS) {
                context->active_shader = shader;
            }
        } else {
            status = sulfur_compute_execute(shader->placed, &work, NULL);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t i = 0; i < work.binding_count; ++i) {
            const sulfur_compute_binding_description *layout = &shader->compute->bindings[i];
            if ((layout->access & SULFUR_COMPUTE_WRITE) != 0U) {
                for (uint32_t j = 0; j < work.binding_count; ++j) {
                    if (bindings[j].binding == layout->binding) {
                        ++bindings[j].buffer->content_revision;
                        break;
                    }
                }
            }
        }
    }
    free(bindings);
    return status;
}

sulfur_status sulfur_graphics_shader_dispatch_compute_batch(sulfur_graphics_context *context,
    const sulfur_graphics_compute_stage *stages, size_t stage_count)
{
    if (context == NULL || (stage_count != 0U && stages == NULL) || stage_count > UINT32_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (stage_count == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    bool all_resident_buffers = true;
    size_t total_bindings = 0U;
    for (size_t i = 0U; i < stage_count; ++i) {
        const sulfur_graphics_compute_stage *stage = &stages[i];
        const sulfur_graphics_shader *shader = stage->shader;
        const sulfur_graphics_shader_dispatch *dispatch = &stage->dispatch;
        if (shader == NULL || shader->context != context ||
            shader->kind != SULFUR_GRAPHICS_SHADER_COMPUTE ||
            (stage->dependencies & ~SULFUR_COMPUTE_DEPENDENCY_ALL) != 0U ||
            dispatch->buffer_count != shader->compute->binding_count ||
            (dispatch->buffer_count != 0U && dispatch->buffers == NULL) ||
            dispatch->image_count != shader->image_count ||
            (dispatch->image_count != 0U && dispatch->images == NULL)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (shader->image_count != 0U || shader->resident == NULL) {
            all_resident_buffers = false;
        }
        for (uint32_t j = 0U; j < dispatch->buffer_count; ++j) {
            if (dispatch->buffers[j].buffer == NULL) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            if (!sulfur_device_shares_queue(dispatch->buffers[j].buffer->device, context->device)) {
                all_resident_buffers = false;
            }
        }
        if (dispatch->buffer_count > SIZE_MAX - total_bindings) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        total_bindings += dispatch->buffer_count;
    }
    if (!all_resident_buffers) {
        for (size_t i = 0U; i < stage_count; ++i) {
            sulfur_status status = sulfur_graphics_shader_dispatch_compute(stages[i].shader, &stages[i].dispatch);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = sulfur_graphics_flush_shader_work(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_compute_stage *compute_stages = calloc(stage_count, sizeof(*compute_stages));
    sulfur_compute_buffer_binding *bindings = total_bindings != 0U
        ? calloc(total_bindings, sizeof(*bindings)) : NULL;
    if (compute_stages == NULL || (total_bindings != 0U && bindings == NULL)) {
        free(compute_stages);
        free(bindings);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t offset = 0U;
    for (size_t i = 0U; i < stage_count; ++i) {
        const sulfur_graphics_compute_stage *stage = &stages[i];
        const sulfur_graphics_shader_dispatch *dispatch = &stage->dispatch;
        for (uint32_t j = 0U; j < dispatch->buffer_count; ++j) {
            const sulfur_graphics_shader_buffer_binding *binding = &dispatch->buffers[j];
            bindings[offset + j] = (sulfur_compute_buffer_binding){
                binding->binding, binding->buffer, binding->offset, binding->size};
        }
        compute_stages[i] = (sulfur_compute_stage){
            .pipeline = stage->shader->resident,
            .dispatch = {
                .bindings = dispatch->buffer_count != 0U ? bindings + offset : NULL,
                .binding_count = dispatch->buffer_count,
                .push_constants = dispatch->push_constants,
                .push_constant_size = dispatch->push_constant_size,
            },
            .dependencies = stage->dependencies,
        };
        memcpy(compute_stages[i].dispatch.workgroups, dispatch->workgroup_count,
               sizeof(compute_stages[i].dispatch.workgroups));
        offset += dispatch->buffer_count;
    }
    const sulfur_compute_batch batch = {
        .stages = compute_stages,
        .stage_count = (uint32_t)stage_count,
    };
    sulfur_graphics_shader *leader = stages[0].shader;
    status = sulfur_compute_submit_batch(&batch, &leader->execution);
    if (status == SULFUR_STATUS_SUCCESS) {
        const uint64_t id = ++context->batch_submission;
        context->active_shader = leader;
        for (size_t i = 0U; i < stage_count; ++i) {
            stages[i].shader->batched_submission = id;
            const sulfur_compute_dispatch *work = &compute_stages[i].dispatch;
            for (uint32_t j = 0U; j < work->binding_count; ++j) {
                const sulfur_compute_binding_description *layout = &stages[i].shader->compute->bindings[j];
                if ((layout->access & SULFUR_COMPUTE_WRITE) != 0U) {
                    for (uint32_t k = 0U; k < work->binding_count; ++k) {
                        if (work->bindings[k].binding == layout->binding) {
                            ++work->bindings[k].buffer->content_revision;
                            break;
                        }
                    }
                }
            }
        }
    }
    free(compute_stages);
    free(bindings);
    return status;
}

sulfur_status sulfur_graphics_flush_shader_work(sulfur_graphics_context *context)
{
    return context == NULL || context->active_shader == NULL ? SULFUR_STATUS_SUCCESS
        : sulfur_graphics_shader_wait(context->active_shader);
}

sulfur_status sulfur_graphics_shader_destroy(sulfur_graphics_shader *shader)
{
    if (shader == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (shader->references != 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (shader->kind == SULFUR_GRAPHICS_SHADER_COMPUTE) {
        sulfur_status status = sulfur_graphics_shader_wait(shader);
        --shader->context->shader_count;
        graphics_shader_free(shader);
        return status;
    }
    VkResult result = shader->pipelines == NULL ? VK_SUCCESS : graphics_wait_for_release(shader->context);
    if (result != VK_SUCCESS && result != VK_ERROR_DEVICE_LOST) {
        return sulfur_vk_status(result);
    }
    --shader->context->shader_count;
    graphics_shader_free(shader);
    return sulfur_vk_status(result);
}

static struct graphics_shader_pipeline *graphics_shader_find_pipeline(sulfur_graphics_target *target,
    const struct sulfur_graphics_draw *draw)
{
    for (struct graphics_shader_pipeline *pipeline = draw->shader->pipelines; pipeline != NULL; pipeline = pipeline->next) {
        if (pipeline->color == target->format && pipeline->depth == target->depth_format &&
            pipeline->offscreen == target->offscreen && pipeline->topology == draw->topology &&
            pipeline->state == draw->pipeline_state &&
            pipeline->normals == (draw->geometry != NULL && draw->geometry->has_normals)) {
            return pipeline;
        }
    }
    return NULL;
}

static sulfur_status graphics_prepare_shader(sulfur_graphics_target *target, const struct sulfur_graphics_draw *draw)
{
    if (graphics_shader_find_pipeline(target, draw) != NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_graphics_shader *shader = draw->shader;
    struct graphics_shader_pipeline *pipeline = calloc(1U, sizeof(*pipeline));
    if (pipeline == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const VkPipelineShaderStageCreateInfo stages[] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT,
         .module = shader->vertex, .pName = shader->vertex_entry},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
         .module = shader->fragment, .pName = shader->fragment_entry},
    };
    bool geometry = draw->geometry != NULL;
    bool normals = geometry && draw->geometry->has_normals;
    sulfur_status status = graphics_create_draw_pipeline(target, shader->layout, stages, 2U, draw->topology,
        draw->pipeline_state, normals, geometry ? normals ? 4U : 3U : 0U,
        false, normals, false, false, !geometry, &pipeline->handle);
    if (status != SULFUR_STATUS_SUCCESS) {
        vkDestroyPipeline(target->context->device->logical, pipeline->handle, NULL);
        free(pipeline);
        return status;
    }
    pipeline->color = target->format;
    pipeline->depth = target->depth_format;
    pipeline->normals = normals;
    pipeline->offscreen = target->offscreen;
    pipeline->topology = draw->topology;
    pipeline->state = draw->pipeline_state;
    pipeline->next = shader->pipelines;
    shader->pipelines = pipeline;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status graphics_select_present_mode(const sulfur_graphics_target *target,
    VkPresentModeKHR *mode)
{
    *mode = VK_PRESENT_MODE_FIFO_KHR;
    if (target->presentation_preference == SULFUR_PRESENTATION_VSYNC) {
        return SULFUR_STATUS_SUCCESS;
    }
    VkPhysicalDevice physical = target->context->device->physical;
    VkResult result;
    do {
        uint32_t count = 0U;
        result = vkGetPhysicalDeviceSurfacePresentModesKHR(physical, target->surface, &count, NULL);
        if (result != VK_SUCCESS) {
            return sulfur_vk_status(result);
        }
        if (count == 0U) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        VkPresentModeKHR *available = calloc(count, sizeof(*available));
        if (available == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        result = vkGetPhysicalDeviceSurfacePresentModesKHR(physical, target->surface, &count, available);
        if (result == VK_SUCCESS) {
            for (uint32_t i = 0U; i < count; ++i) {
                if (target->presentation_preference == SULFUR_PRESENTATION_ALLOW_TEARING &&
                    available[i] == VK_PRESENT_MODE_IMMEDIATE_KHR) {
                    *mode = VK_PRESENT_MODE_IMMEDIATE_KHR;
                    break;
                }
                if (available[i] == VK_PRESENT_MODE_MAILBOX_KHR) {
                    *mode = VK_PRESENT_MODE_MAILBOX_KHR;
                }
            }
        }
        free(available);
    } while (result == VK_INCOMPLETE);
    return sulfur_vk_status(result);
}

static sulfur_status graphics_make_swapchain(sulfur_graphics_target *target)
{
    sulfur_device *sulfur = target->context->device;
    VkDevice device = sulfur->logical;
    VkSurfaceCapabilitiesKHR capabilities;
    VkResult result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(sulfur->physical,
                                                                 target->surface, &capabilities);
    if (result != VK_SUCCESS) {
        return sulfur_vk_status(result);
    }
    uint32_t format_count = 0U;
    result = vkGetPhysicalDeviceSurfaceFormatsKHR(sulfur->physical, target->surface,
                                                   &format_count, NULL);
    if (result != VK_SUCCESS || format_count == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    VkSurfaceFormatKHR *formats = calloc(format_count, sizeof(*formats));
    if (formats == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    result = vkGetPhysicalDeviceSurfaceFormatsKHR(sulfur->physical, target->surface,
                                                   &format_count, formats);
    if (result != VK_SUCCESS) {
        free(formats);
        return sulfur_vk_status(result);
    }
    VkSurfaceFormatKHR selected = formats[0];
    if (format_count == 1U && selected.format == VK_FORMAT_UNDEFINED) {
        selected.format = VK_FORMAT_B8G8R8A8_UNORM;
        selected.colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    }
    bool found_srgb = false;
    for (uint32_t i = 0U; i < format_count; ++i) {
        if (formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR &&
            formats[i].format == VK_FORMAT_B8G8R8A8_SRGB) {
            selected = formats[i];
            found_srgb = true;
            break;
        }
        if (formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR &&
            formats[i].format == VK_FORMAT_R8G8B8A8_SRGB) {
            selected = formats[i];
            found_srgb = true;
        }
    }
    if (!found_srgb) {
        for (uint32_t i = 0U; i < format_count; ++i) {
            if (formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR &&
                formats[i].format == VK_FORMAT_B8G8R8A8_UNORM) {
                selected = formats[i];
                break;
            }
            if (formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR &&
                formats[i].format == VK_FORMAT_R8G8B8A8_UNORM) {
                selected = formats[i];
            }
        }
    }
    free(formats);
    if ((capabilities.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    VkExtent2D extent = capabilities.currentExtent;
    if (extent.width == UINT32_MAX) {
        extent.width = sulfur_graphics_scaled_extent(target->width, target->scale);
        extent.height = sulfur_graphics_scaled_extent(target->height, target->scale);
        if (extent.width < capabilities.minImageExtent.width) {
            extent.width = capabilities.minImageExtent.width;
        }
        if (extent.height < capabilities.minImageExtent.height) {
            extent.height = capabilities.minImageExtent.height;
        }
        if (extent.width > capabilities.maxImageExtent.width) {
            extent.width = capabilities.maxImageExtent.width;
        }
        if (extent.height > capabilities.maxImageExtent.height) {
            extent.height = capabilities.maxImageExtent.height;
        }
    }
    if (extent.width == 0U || extent.height == 0U) {
        target->suspended = true;
        return SULFUR_STATUS_SUCCESS;
    }
    target->suspended = false;
    uint32_t image_count = capabilities.minImageCount + 1U;
    if (capabilities.maxImageCount != 0U && image_count > capabilities.maxImageCount) {
        image_count = capabilities.maxImageCount;
    }
    VkPresentModeKHR present_mode;
    sulfur_status mode_status = graphics_select_present_mode(target, &present_mode);
    if (mode_status != SULFUR_STATUS_SUCCESS) {
        return mode_status;
    }
    const VkSwapchainKHR old_swapchain = target->swapchain;
    if (old_swapchain != VK_NULL_HANDLE) {
        sulfur_status retirement_status = graphics_retire_swapchain(target);
        if (retirement_status != SULFUR_STATUS_SUCCESS) {
            return retirement_status;
        }
        target->presentation_mode = SULFUR_PRESENTATION_UNCONFIGURED;
    }
    VkCompositeAlphaFlagBitsKHR composite_alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if ((capabilities.supportedCompositeAlpha & composite_alpha) == 0U) {
        const VkCompositeAlphaFlagBitsKHR candidates[] = {
            VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
            VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,
            VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
        };
        for (size_t i = 0U; i < sizeof(candidates) / sizeof(candidates[0]); ++i) {
            if ((capabilities.supportedCompositeAlpha & candidates[i]) != 0U) {
                composite_alpha = candidates[i];
                break;
            }
        }
    }
    target->transfer_source = (capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0U;
    const VkSwapchainCreateInfoKHR swapchain_info = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = target->surface,
        .minImageCount = image_count,
        .imageFormat = selected.format,
        .imageColorSpace = selected.colorSpace,
        .imageExtent = extent,
        .imageArrayLayers = 1U,
        .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
            (target->transfer_source ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0U),
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform = capabilities.currentTransform,
        .compositeAlpha = composite_alpha,
        .presentMode = present_mode,
        .clipped = VK_TRUE,
        .oldSwapchain = old_swapchain,
    };
    result = vkCreateSwapchainKHR(device, &swapchain_info, NULL, &target->swapchain);
    if (result == VK_SUCCESS) {
        ++target->swapchain_generation;
    }
    graphics_trace_wsi(target, "create", UINT32_MAX, result);
    if (result != VK_SUCCESS) {
        return sulfur_vk_status(result);
    }
    target->extent = extent;
    target->format = selected.format;
    result = vkGetSwapchainImagesKHR(device, target->swapchain, &target->image_count, NULL);
    if (result != VK_SUCCESS || target->image_count == 0U) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    target->images = calloc(target->image_count, sizeof(*target->images));
    target->views = calloc(target->image_count, sizeof(*target->views));
    target->framebuffers = calloc(target->image_count, sizeof(*target->framebuffers));
    target->rendered = calloc(target->image_count, sizeof(*target->rendered));
    target->presented = calloc(target->image_count, sizeof(*target->presented));
    if (target->context->device->present_fences) {
        target->present_fences = calloc(target->image_count, sizeof(*target->present_fences));
    }
    if (target->images == NULL || target->views == NULL ||
        target->framebuffers == NULL || target->rendered == NULL ||
        target->presented == NULL ||
        (target->context->device->present_fences && target->present_fences == NULL)) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    result = vkGetSwapchainImagesKHR(device, target->swapchain, &target->image_count,
                                     target->images);
    if (result != VK_SUCCESS) {
        return sulfur_vk_status(result);
    }
    sulfur_status status = graphics_make_depth(target, extent.width, extent.height);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = graphics_make_pipeline(target);
    }
    for (uint32_t i = 0U; i < 5U && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = graphics_make_geometry_pipelines(target, SULFUR_GRAPHICS_PIPELINE_UNLIT, i, 0U, false);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = graphics_make_geometry_pipelines(target, SULFUR_GRAPHICS_PIPELINE_TEXTURE, i, 0U, false);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    for (uint32_t i = 0U; i < target->image_count; ++i) {
        const VkImageViewCreateInfo view_info = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = target->images[i],
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = target->format,
            .components = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                           VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY},
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U},
        };
        result = vkCreateImageView(device, &view_info, NULL, &target->views[i]);
        if (result != VK_SUCCESS) {
            return sulfur_vk_status(result);
        }
        const VkImageView framebuffer_views[2] = {target->views[i], target->depth_view};
        const VkFramebufferCreateInfo framebuffer_info = {
            .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
            .renderPass = target->render_pass,
            .attachmentCount = 2U,
            .pAttachments = framebuffer_views,
            .width = extent.width,
            .height = extent.height,
            .layers = 1U,
        };
        result = vkCreateFramebuffer(device, &framebuffer_info, NULL,
                                     &target->framebuffers[i]);
        if (result != VK_SUCCESS) {
            return sulfur_vk_status(result);
        }
        const VkSemaphoreCreateInfo semaphore_info = {
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
        };
        result = vkCreateSemaphore(device, &semaphore_info, NULL, &target->rendered[i]);
        if (result == VK_SUCCESS && target->present_fences != NULL) {
            const VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            result = vkCreateFence(device, &fence_info, NULL, &target->present_fences[i]);
        }
        if (result != VK_SUCCESS) {
            return sulfur_vk_status(result);
        }
    }
    target->presentation_mode = present_mode == VK_PRESENT_MODE_IMMEDIATE_KHR
        ? SULFUR_PRESENTATION_IMMEDIATE : present_mode == VK_PRESENT_MODE_MAILBOX_KHR
        ? SULFUR_PRESENTATION_LATEST : SULFUR_PRESENTATION_QUEUED;
    target->applied_presentation_preference = target->presentation_preference;
    target->recreate_swapchain = false;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_target_set_presentation_preference(sulfur_graphics_target *target,
    sulfur_graphics_presentation_preference preference)
{
    if (target == NULL || preference < SULFUR_PRESENTATION_VSYNC ||
        preference > SULFUR_PRESENTATION_ALLOW_TEARING) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (target->surface == VK_NULL_HANDLE) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (target->closing) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    target->presentation_preference = preference;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_target_get_presentation_information(const sulfur_graphics_target *target,
    sulfur_graphics_presentation_information *info)
{
    if (target == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (target->surface == VK_NULL_HANDLE) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    *info = (sulfur_graphics_presentation_information){
        .requested = target->presentation_preference,
        .effective = target->presentation_mode,
        .change_pending = target->presentation_mode == SULFUR_PRESENTATION_UNCONFIGURED ||
            target->presentation_preference != target->applied_presentation_preference,
    };
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_target_create(sulfur_graphics_context *context,
                                            VkSurfaceKHR borrowed_surface,
                                            sulfur_graphics_target **target)
{
    if (context == NULL || borrowed_surface == VK_NULL_HANDLE || target == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *target = NULL;
    sulfur_status status = graphics_select_device(context, borrowed_surface);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (context->texture_descriptor_layout == VK_NULL_HANDLE) {
        const VkDescriptorSetLayoutBinding binding = {
            .binding = 0U,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1U,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        };
        const VkDescriptorSetLayoutCreateInfo texture_layout = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = 1U,
            .pBindings = &binding,
        };
        VkResult layout_result = vkCreateDescriptorSetLayout(context->device->logical,
            &texture_layout, NULL, &context->texture_descriptor_layout);
        if (layout_result != VK_SUCCESS) {
            return sulfur_vk_status(layout_result);
        }
    }
    sulfur_graphics_target *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->context = context;
    created->surface = borrowed_surface;
    created->trace_wsi = getenv("SULFUR_WSI_TRACE") != NULL;
    VkDevice device = context->device->logical;
    const VkDescriptorSetLayoutBinding bindings[3] = {
        {.binding = 0U, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .descriptorCount = 1U, .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT},
        {.binding = 1U, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .descriptorCount = 1U, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT},
        {.binding = 2U, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .descriptorCount = 1U, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT},
    };
    const VkDescriptorSetLayoutCreateInfo layout_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 3U,
        .pBindings = bindings,
    };
    VkResult result = vkCreateDescriptorSetLayout(device, &layout_info, NULL,
                                                   &created->descriptor_layout);
    if (result == VK_SUCCESS) {
        const VkDescriptorPoolSize pool_size = {
            .type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 3U,
        };
        const VkDescriptorPoolCreateInfo pool_info = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .maxSets = 1U,
            .poolSizeCount = 1U,
            .pPoolSizes = &pool_size,
        };
        result = vkCreateDescriptorPool(device, &pool_info, NULL,
                                        &created->descriptor_pool);
    }
    if (result == VK_SUCCESS) {
        const VkDescriptorSetAllocateInfo set_info = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = created->descriptor_pool,
            .descriptorSetCount = 1U,
            .pSetLayouts = &created->descriptor_layout,
        };
        result = vkAllocateDescriptorSets(device, &set_info, &created->descriptor_set);
    }
    if (result == VK_SUCCESS) {
        const VkCommandPoolCreateInfo pool_info = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
            .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
            .queueFamilyIndex = context->device->queue_family,
        };
        result = vkCreateCommandPool(device, &pool_info, NULL, &created->command_pool);
    }
    if (result == VK_SUCCESS) {
        const VkCommandBufferAllocateInfo command_info = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = created->command_pool,
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1U,
        };
        result = vkAllocateCommandBuffers(device, &command_info,
                                          &created->command_buffer);
    }
    if (result == VK_SUCCESS) {
        const VkSemaphoreCreateInfo semaphore_info = {
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
        };
        result = vkCreateSemaphore(device, &semaphore_info, NULL, &created->acquired);
    }
    if (result == VK_SUCCESS) {
        const VkFenceCreateInfo fence_info = {
            .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
            .flags = VK_FENCE_CREATE_SIGNALED_BIT,
        };
        result = vkCreateFence(device, &fence_info, NULL, &created->fence);
    }
    if (result == VK_SUCCESS) {
        const VkFenceCreateInfo fence_info = {
            .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        };
        result = vkCreateFence(device, &fence_info, NULL, &created->acquire_fence);
    }
    if (result != VK_SUCCESS) {
        sulfur_graphics_target_destroy(created);
        return sulfur_vk_status(result);
    }
    created->registered = true;
    ++context->target_count;
    *target = created;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status graphics_make_color_image(sulfur_graphics_texture *tex,
    const VkImageCreateInfo *image_info, struct sulfur_memory_budget *budget)
{
    sulfur_device *sulfur = tex->context->device;
    VkDevice device = sulfur->logical;
    VkResult result = vkCreateImage(device, image_info, NULL, &tex->image);
    if (result == VK_SUCCESS) {
        VkMemoryRequirements requirements;
        vkGetImageMemoryRequirements(device, tex->image, &requirements);
        uint32_t memory_type = UINT32_MAX;
        for (uint32_t pass = 0U; pass < 2U && memory_type == UINT32_MAX; ++pass) {
            for (uint32_t i = 0U; i < sulfur->memory_properties.memoryTypeCount; ++i) {
                if ((requirements.memoryTypeBits & (1U << i)) != 0U &&
                    (pass != 0U || (sulfur->memory_properties.memoryTypes[i].propertyFlags &
                                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0U)) {
                    memory_type = i;
                    break;
                }
            }
        }
        if (memory_type == UINT32_MAX) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        const VkMemoryAllocateInfo allocation = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = requirements.size,
            .memoryTypeIndex = memory_type,
        };
        if (!sulfur_memory_budget_acquire(budget, requirements.size)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        tex->budget = budget;
        tex->allocated_size = requirements.size;
        result = sulfur_device_allocate_memory(sulfur, &allocation, &tex->memory);
    }
    if (result == VK_SUCCESS) {
        result = vkBindImageMemory(device, tex->image, tex->memory, 0U);
    }
    if (result == VK_SUCCESS) {
        const VkImageViewCreateInfo view_info = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = tex->image,
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = image_info->format,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U},
        };
        result = vkCreateImageView(device, &view_info, NULL, &tex->view);
    }
    return sulfur_vk_status(result);
}

static sulfur_status graphics_make_offscreen_resources(sulfur_graphics_target *target,
                                                     uint32_t width, uint32_t height)
{
    sulfur_device *sulfur = target->context->device;
    VkDevice device = sulfur->logical;
    VkFormatProperties properties;
    vkGetPhysicalDeviceFormatProperties(sulfur->physical, target->format,
                                        &properties);
    const VkFormatFeatureFlags required_features =
        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    if ((properties.optimalTilingFeatures & required_features) != required_features) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    VkImageFormatProperties image_properties;
    VkResult format_result = vkGetPhysicalDeviceImageFormatProperties(sulfur->physical,
        target->format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        0U, &image_properties);
    if (format_result != VK_SUCCESS || width > image_properties.maxExtent.width ||
        height > image_properties.maxExtent.height) {
        return SULFUR_STATUS_UNSUPPORTED;
    }

    sulfur_graphics_texture *tex = calloc(1U, sizeof(*tex));
    if (tex == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    tex->context = target->context;
    tex->owner_target = target;
    tex->width = width;
    tex->height = height;
    tex->mip_levels = 1U;
    tex->depth = tex->array_layers = 1U;
    tex->view_type = VK_IMAGE_VIEW_TYPE_2D;
    tex->premultiplied = true;
    tex->hdr = target->format == VK_FORMAT_R32G32B32A32_SFLOAT;
    tex->usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

    const VkImageCreateInfo image_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = target->format,
        .extent = {width, height, 1U},
        .mipLevels = 1U,
        .arrayLayers = 1U,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                 VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    sulfur_status image_status = graphics_make_color_image(tex, &image_info, target->budget);
    if (image_status != SULFUR_STATUS_SUCCESS) {
        graphics_texture_cleanup(tex);
        return image_status;
    }
    VkResult result = VK_SUCCESS;
    for (uint32_t i = 0U; i < 2U && result == VK_SUCCESS; ++i) {
        const VkSamplerCreateInfo sampler_info = {
            .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .magFilter = i == 0U ? VK_FILTER_NEAREST : VK_FILTER_LINEAR,
            .minFilter = i == 0U ? VK_FILTER_NEAREST : VK_FILTER_LINEAR,
            .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
            .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .maxLod = 0.0f,
        };
        result = vkCreateSampler(device, &sampler_info, NULL, &tex->samplers[i]);
    }
    if (result == VK_SUCCESS) {
        const VkDescriptorPoolSize size = {
            .type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 2U,
        };
        const VkDescriptorPoolCreateInfo pool_info = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .maxSets = 2U,
            .poolSizeCount = 1U,
            .pPoolSizes = &size,
        };
        result = vkCreateDescriptorPool(device, &pool_info, NULL, &tex->descriptor_pool);
    }
    if (result == VK_SUCCESS) {
        const VkDescriptorSetLayout layouts[2] = {
            target->context->texture_descriptor_layout,
            target->context->texture_descriptor_layout,
        };
        const VkDescriptorSetAllocateInfo set_info = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = tex->descriptor_pool,
            .descriptorSetCount = 2U,
            .pSetLayouts = layouts,
        };
        result = vkAllocateDescriptorSets(device, &set_info, tex->descriptor_sets);
    }
    if (result == VK_SUCCESS) {
        const VkCommandPoolCreateInfo pool_info = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
            .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
            .queueFamilyIndex = sulfur->queue_family,
        };
        result = vkCreateCommandPool(device, &pool_info, NULL, &tex->upload_pool);
    }
    if (result == VK_SUCCESS) {
        const VkCommandBufferAllocateInfo command_info = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = tex->upload_pool,
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1U,
        };
        result = vkAllocateCommandBuffers(device, &command_info, &tex->upload_command);
    }
    if (result == VK_SUCCESS) {
        const VkFenceCreateInfo fence_info = {
            .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        };
        result = vkCreateFence(device, &fence_info, NULL, &tex->upload_fence);
    }
    if (result != VK_SUCCESS) {
        graphics_texture_cleanup(tex);
        return sulfur_vk_status(result);
    }
    for (uint32_t i = 0U; i < 2U; ++i) {
        const VkDescriptorImageInfo image = {
            .sampler = tex->samplers[i],
            .imageView = tex->view,
            .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
        const VkWriteDescriptorSet write = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet = tex->descriptor_sets[i],
            .dstBinding = 0U,
            .descriptorCount = 1U,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = &image,
        };
        vkUpdateDescriptorSets(device, 1U, &write, 0U, NULL);
    }

    target->offscreen_texture = tex;
    target->extent = (VkExtent2D){width, height};
    target->image_count = 1U;
    target->framebuffers = calloc(1U, sizeof(*target->framebuffers));
    if (target->framebuffers == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }

    sulfur_status depth_status = graphics_make_depth(target, width, height);
    if (depth_status != SULFUR_STATUS_SUCCESS) {
        return depth_status;
    }

    sulfur_status pass_status = graphics_make_color_pass(target, false, false, &target->render_pass);
    if (pass_status != SULFUR_STATUS_SUCCESS) {
        return pass_status;
    }
    if (result == VK_SUCCESS) {
        const VkImageView framebuffer_views[2] = {tex->view, target->depth_view};
        const VkFramebufferCreateInfo fb_info = {
            .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
            .renderPass = target->render_pass,
            .attachmentCount = 2U,
            .pAttachments = framebuffer_views,
            .width = width,
            .height = height,
            .layers = 1U,
        };
        result = vkCreateFramebuffer(device, &fb_info, NULL, &target->framebuffers[0]);
    }
    if (result != VK_SUCCESS) {
        return sulfur_vk_status(result);
    }
    sulfur_status status = graphics_make_pipeline(target);
    for (uint32_t i = 0U; i < 5U && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = graphics_make_geometry_pipelines(target, SULFUR_GRAPHICS_PIPELINE_UNLIT, i, 0U, false);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = graphics_make_geometry_pipelines(target, SULFUR_GRAPHICS_PIPELINE_TEXTURE, i, 0U, false);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    result = sulfur_device_wait_fences(target->context->device, 1U, &target->fence, VK_TRUE, UINT64_MAX);
    if (result == VK_SUCCESS) {
        result = vkResetCommandBuffer(target->command_buffer, 0U);
    }
    if (result == VK_SUCCESS) {
        const VkCommandBufferBeginInfo begin = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        };
        result = vkBeginCommandBuffer(target->command_buffer, &begin);
    }
    if (result == VK_SUCCESS) {
        const VkImageMemoryBarrier to_clear = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = 0U,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = tex->image,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U},
        };
        vkCmdPipelineBarrier(target->command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, 0U, 0U, NULL, 0U, NULL, 1U, &to_clear);
        const VkClearColorValue zero = {.float32 = {0.0f, 0.0f, 0.0f, 0.0f}};
        const VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U};
        vkCmdClearColorImage(target->command_buffer, tex->image,
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1U, &range);
        const VkImageMemoryBarrier to_sample = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = tex->image,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U},
        };
        vkCmdPipelineBarrier(target->command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0U, 0U, NULL, 0U, NULL, 1U, &to_sample);
        result = vkEndCommandBuffer(target->command_buffer);
    }
    if (result == VK_SUCCESS) {
        result = vkResetFences(device, 1U, &target->fence);
    }
    if (result == VK_SUCCESS) {
        const VkSubmitInfo submit = {
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .commandBufferCount = 1U,
            .pCommandBuffers = &target->command_buffer,
        };
        result = sulfur_device_queue_submit(sulfur, 1U, &submit, target->fence);
    }
    if (result == VK_SUCCESS) {
        result = sulfur_device_wait_fences(target->context->device, 1U, &target->fence, VK_TRUE, UINT64_MAX);
    }
    if (result != VK_SUCCESS) {
        return sulfur_vk_status(result);
    }
    tex->initialized = true;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status graphics_make_shadow_resources(sulfur_graphics_target *target,
    uint32_t width, uint32_t height)
{
    const sulfur_device *sulfur = target->context->device;
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(sulfur->physical, &properties);
    if (width > properties.limits.maxFramebufferWidth || height > properties.limits.maxFramebufferHeight) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_status status = graphics_make_depth(target, width, height);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    target->framebuffers = calloc(1U, sizeof(*target->framebuffers));
    sulfur_graphics_texture *texture = calloc(1U, sizeof(*texture));
    if (target->framebuffers == NULL || texture == NULL) {
        free(texture);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *texture = (sulfur_graphics_texture){
        .shadow = true, .context = target->context, .owner_target = target,
        .width = width, .height = height, .view = target->depth_view, .view_type = VK_IMAGE_VIEW_TYPE_2D,
    };
    target->offscreen_texture = texture;
    target->image_count = 1U;
    target->extent = (VkExtent2D){width, height};
    const VkAttachmentDescription attachment = {
        .format = target->depth_format, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
        .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
    };
    const VkAttachmentReference reference = {0U, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    const VkSubpassDescription subpass = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .pDepthStencilAttachment = &reference,
    };
    const VkPipelineStageFlags tests = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
        VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    const VkSubpassDependency dependencies[] = {
        {.srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0U,
         .srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | tests, .dstStageMask = tests,
         .srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
         .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT},
        {.srcSubpass = 0U, .dstSubpass = VK_SUBPASS_EXTERNAL, .srcStageMask = tests,
         .dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
         .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT},
    };
    const VkRenderPassCreateInfo render = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1U, .pAttachments = &attachment,
        .subpassCount = 1U, .pSubpasses = &subpass, .dependencyCount = 2U, .pDependencies = dependencies,
    };
    const VkDevice device = sulfur->logical;
    VkResult result = vkCreateRenderPass(device, &render, NULL, &target->render_pass);
    if (result == VK_SUCCESS) {
        const VkFramebufferCreateInfo framebuffer = {
            .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = target->render_pass,
            .attachmentCount = 1U, .pAttachments = &target->depth_view, .width = width, .height = height, .layers = 1U,
        };
        result = vkCreateFramebuffer(device, &framebuffer, NULL, target->framebuffers);
    }
    if (result == VK_SUCCESS) {
        const VkSamplerCreateInfo sampler = {
            .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST,
            .minFilter = VK_FILTER_NEAREST, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
            .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        };
        result = vkCreateSampler(device, &sampler, NULL, &texture->samplers[SULFUR_GRAPHICS_FILTER_NEAREST]);
    }
    if (result == VK_SUCCESS) {
        const VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1U};
        const VkDescriptorPoolCreateInfo pool = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1U,
            .poolSizeCount = 1U, .pPoolSizes = &size,
        };
        result = vkCreateDescriptorPool(device, &pool, NULL, &texture->descriptor_pool);
    }
    if (result == VK_SUCCESS) {
        const VkDescriptorSetAllocateInfo allocate = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = texture->descriptor_pool,
            .descriptorSetCount = 1U, .pSetLayouts = &target->context->texture_descriptor_layout,
        };
        result = vkAllocateDescriptorSets(device, &allocate, texture->descriptor_sets);
    }
    if (result == VK_SUCCESS) {
        const VkDescriptorImageInfo image = {
            .sampler = texture->samplers[0], .imageView = texture->view,
            .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
        };
        const VkWriteDescriptorSet write = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = texture->descriptor_sets[0],
            .descriptorCount = 1U, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &image,
        };
        vkUpdateDescriptorSets(device, 1U, &write, 0U, NULL);
    }
    return sulfur_vk_status(result);
}

static sulfur_status graphics_offscreen_target_create(
    sulfur_graphics_context *context, uint32_t width, uint32_t height,
    VkFormat format, struct sulfur_memory_budget *budget, uint64_t shadow_max_bytes,
    sulfur_graphics_target **target)
{
    if (context == NULL || target == NULL || width == 0U || height == 0U ||
        width > INT32_MAX || height > INT32_MAX || context->target_count == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *target = NULL;
    sulfur_status status = graphics_select_device(context, VK_NULL_HANDLE);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    VkDevice device = context->device->logical;
    if (context->texture_descriptor_layout == VK_NULL_HANDLE) {
        const VkDescriptorSetLayoutBinding binding = {
            .binding = 0U,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1U,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        };
        const VkDescriptorSetLayoutCreateInfo texture_layout = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = 1U,
            .pBindings = &binding,
        };
        VkResult layout_result = vkCreateDescriptorSetLayout(device,
            &texture_layout, NULL, &context->texture_descriptor_layout);
        if (layout_result != VK_SUCCESS) {
            return sulfur_vk_status(layout_result);
        }
    }
    sulfur_graphics_target *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->context = context;
    created->offscreen = true;
    created->format = format;
    created->shadow_atlas = format == VK_FORMAT_UNDEFINED;
    created->shadow_max_bytes = shadow_max_bytes;
    if (!sulfur_memory_budget_acquire(budget, 0U)) {
        free(created);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    created->budget = budget;
    const VkDescriptorSetLayoutBinding bindings[3] = {
        {.binding = 0U, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .descriptorCount = 1U, .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT},
        {.binding = 1U, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .descriptorCount = 1U, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT},
        {.binding = 2U, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .descriptorCount = 1U, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT},
    };
    const VkDescriptorSetLayoutCreateInfo layout_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 3U,
        .pBindings = bindings,
    };
    VkResult result = vkCreateDescriptorSetLayout(device, &layout_info, NULL,
                                                   &created->descriptor_layout);
    if (result == VK_SUCCESS) {
        const VkDescriptorPoolSize pool_size = {
            .type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 3U,
        };
        const VkDescriptorPoolCreateInfo pool_info = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .maxSets = 1U,
            .poolSizeCount = 1U,
            .pPoolSizes = &pool_size,
        };
        result = vkCreateDescriptorPool(device, &pool_info, NULL,
                                        &created->descriptor_pool);
    }
    if (result == VK_SUCCESS) {
        const VkDescriptorSetAllocateInfo set_info = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = created->descriptor_pool,
            .descriptorSetCount = 1U,
            .pSetLayouts = &created->descriptor_layout,
        };
        result = vkAllocateDescriptorSets(device, &set_info, &created->descriptor_set);
    }
    if (result == VK_SUCCESS) {
        const VkCommandPoolCreateInfo pool_info = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
            .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
            .queueFamilyIndex = context->device->queue_family,
        };
        result = vkCreateCommandPool(device, &pool_info, NULL, &created->command_pool);
    }
    if (result == VK_SUCCESS) {
        const VkCommandBufferAllocateInfo command_info = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = created->command_pool,
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1U,
        };
        result = vkAllocateCommandBuffers(device, &command_info,
                                          &created->command_buffer);
    }
    if (result == VK_SUCCESS) {
        const VkFenceCreateInfo fence_info = {
            .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
            .flags = VK_FENCE_CREATE_SIGNALED_BIT,
        };
        result = vkCreateFence(device, &fence_info, NULL, &created->fence);
    }
    if (result != VK_SUCCESS) {
        sulfur_graphics_target_destroy(created);
        return sulfur_vk_status(result);
    }
    status = created->shadow_atlas ? graphics_make_shadow_resources(created, width, height) :
        graphics_make_offscreen_resources(created, width, height);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_target_destroy(created);
        return status;
    }
    created->registered = true;
    ++context->target_count;
    *target = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_offscreen_target_create_budgeted(
    sulfur_graphics_context *context, uint32_t width, uint32_t height,
    struct sulfur_memory_budget *budget, sulfur_graphics_target **target)
{
    return graphics_offscreen_target_create(context, width, height, VK_FORMAT_R8G8B8A8_SRGB, budget, 0U, target);
}

sulfur_status sulfur_graphics_offscreen_target_create_hdr(sulfur_graphics_context *context,
    uint32_t width, uint32_t height, sulfur_graphics_target **target)
{
    return graphics_offscreen_target_create(context, width, height, VK_FORMAT_R32G32B32A32_SFLOAT, NULL, 0U, target);
}

sulfur_status sulfur_graphics_shadow_atlas_create(sulfur_graphics_context *context,
    uint32_t width, uint32_t height, uint64_t max_bytes, sulfur_graphics_target **atlas)
{
    return graphics_offscreen_target_create(context, width, height, VK_FORMAT_UNDEFINED, NULL, max_bytes, atlas);
}

sulfur_status sulfur_graphics_shadow_atlas_memory(const sulfur_graphics_target *atlas, uint64_t *bytes)
{
    if (atlas == NULL || !atlas->shadow_atlas || bytes == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *bytes = atlas->depth_allocated_size;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_offscreen_target_create(sulfur_graphics_context *context,
                                                      uint32_t width, uint32_t height,
                                                      sulfur_graphics_target **target)
{
    return sulfur_graphics_offscreen_target_create_budgeted(context, width, height, NULL,
                                                             target);
}

sulfur_status sulfur_graphics_target_get_texture(sulfur_graphics_target *target,
                                                 sulfur_graphics_texture **borrowed_texture)
{
    if (target == NULL || borrowed_texture == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *borrowed_texture = NULL;
    if (!target->offscreen || target->offscreen_texture == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    *borrowed_texture = target->offscreen_texture;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_target_take_texture(sulfur_graphics_target *target,
                                                 sulfur_graphics_texture **texture)
{
    if (target == NULL || texture == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *texture = NULL;
    if (target->shadow_atlas) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (!target->offscreen || target->offscreen_texture == NULL ||
        target->frame_active || target->offscreen_texture->frame_references != 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_status status = sulfur_graphics_target_wait(target);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (target->context->texture_count == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_graphics_texture *taken = target->offscreen_texture;
    target->offscreen_texture = NULL;
    graphics_destroy_swapchain(target);
    taken->owner_target = NULL;
    taken->initialized = true;
    ++target->context->texture_count;
    *texture = taken;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status graphics_target_copy_pixels(sulfur_graphics_target *target, sulfur_buffer *buffer, bool hdr)
{
    if (!target || !buffer || !target->offscreen || target->shadow_atlas || !target->offscreen_texture ||
        target->offscreen_texture->hdr != hdr || target->context->device != buffer->device) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (target->frame_active) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    const uint64_t pixel_count = (uint64_t)target->extent.width * target->extent.height;
    if (pixel_count > buffer->size / (hdr ? 4U * sizeof(float) : 4U) ||
        !target->offscreen_texture->initialized) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_status status = sulfur_graphics_target_wait(target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_device *sulfur = target->context->device;
    VkDevice device = sulfur->logical;
    VkResult result = vkResetCommandPool(device, target->command_pool, 0U);
    if (result == VK_SUCCESS) {
        VkCommandBufferBeginInfo begin = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        };
        result = vkBeginCommandBuffer(target->command_buffer, &begin);
    }
    if (result == VK_SUCCESS) {
        VkImageMemoryBarrier barrier = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = target->offscreen_texture->image,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U},
        };
        vkCmdPipelineBarrier(target->command_buffer,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, 0U, 0U, NULL, 0U, NULL, 1U, &barrier);
        VkBufferImageCopy copy = {
            .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 0U, 1U},
            .imageExtent = {target->extent.width, target->extent.height, 1U},
        };
        vkCmdCopyImageToBuffer(target->command_buffer,
            target->offscreen_texture->image,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer->handle, 1U, &copy);
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier(target->command_buffer,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0U, 0U, NULL, 0U, NULL,
            1U, &barrier);
        result = vkEndCommandBuffer(target->command_buffer);
    }
    if (result == VK_SUCCESS) {
        result = vkResetFences(device, 1U, &target->fence);
    }
    if (result == VK_SUCCESS) {
        VkSubmitInfo submit = {
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .commandBufferCount = 1U,
            .pCommandBuffers = &target->command_buffer,
        };
        result = sulfur_device_queue_submit(sulfur, 1U, &submit, target->fence);
        if (result == VK_SUCCESS) {
            result = sulfur_device_wait_fences(target->context->device, 1U, &target->fence, VK_TRUE, UINT64_MAX);
        }
    }
    status = sulfur_vk_status(result);
    if (status != SULFUR_STATUS_SUCCESS) {
        target->failure_status = status;
    }
    return status;
}

static sulfur_status graphics_target_read(sulfur_graphics_target *target,
    void *pixels, size_t byte_count, bool hdr)
{
    if (target == NULL || pixels == NULL || !target->offscreen || target->shadow_atlas ||
        target->offscreen_texture == NULL || target->offscreen_texture->hdr != hdr) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (target->frame_active) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    const uint64_t pixel_count = (uint64_t)target->extent.width * target->extent.height;
    const size_t pixel_size = hdr ? 4U * sizeof(float) : 4U;
    if (pixel_count > SIZE_MAX / pixel_size || byte_count < (size_t)pixel_count * pixel_size) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t required = (size_t)pixel_count * pixel_size;
    sulfur_device *sulfur = target->context->device;
    sulfur_buffer *staging = NULL;
    sulfur_buffer_description desc = {
        .size = required,
        .usage = SULFUR_BUFFER_TRANSFER_DESTINATION,
        .preference = SULFUR_MEMORY_HOST,
        .required = {.host_visible = true},
        .preferred = {.host_coherent = true},
    };
    sulfur_status status = sulfur_buffer_create_on_device(sulfur, &desc, &staging);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = graphics_target_copy_pixels(target, staging, hdr);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_buffer_read(staging, 0U, pixels, required);
    }
    sulfur_buffer_destroy(staging);
    return status;
}

static void graphics_unpremultiply_rgba8(uint8_t *pixels, size_t pixel_count)
{
    float srgb_table[256];
    for (size_t v = 0U; v < 256U; ++v) {
        srgb_table[v] = graphics_srgb_to_linear((float)v / 255.0f);
    }
    for (size_t i = 0U; i < pixel_count; ++i) {
        uint8_t a_byte = pixels[i * 4U + 3U];
        if (a_byte == 0U) {
            pixels[i * 4U] = 0U;
            pixels[i * 4U + 1U] = 0U;
            pixels[i * 4U + 2U] = 0U;
        } else if (a_byte < 255U) {
            float inv_a = 255.0f / (float)a_byte;
            for (size_t c = 0U; c < 3U; ++c) {
                float straight = srgb_table[pixels[i * 4U + c]] * inv_a;
                pixels[i * 4U + c] =
                    (uint8_t)lroundf(graphics_linear_to_srgb(straight) * 255.0f);
            }
        }
    }
}

sulfur_status sulfur_graphics_target_read_rgba8(sulfur_graphics_target *target,
                                                uint8_t *pixels, size_t byte_count)
{
    sulfur_status status = graphics_target_read(target, pixels, byte_count, false);
    if (status == SULFUR_STATUS_SUCCESS && target->offscreen_texture->premultiplied) {
        graphics_unpremultiply_rgba8(pixels, (size_t)target->extent.width * target->extent.height);
    }
    return status;
}

sulfur_status sulfur_graphics_target_read_rgba32f(sulfur_graphics_target *target,
    float *pixels, size_t value_count)
{
    if (value_count > SIZE_MAX / sizeof(*pixels)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return graphics_target_read(target, pixels, value_count * sizeof(*pixels), true);
}

static VkFormat graphics_texture_format(const sulfur_graphics_texture *texture)
{
    if (texture->upload_format != VK_FORMAT_UNDEFINED) {
        return texture->upload_format;
    }
    return texture->hdr ? VK_FORMAT_R32G32B32A32_SFLOAT : VK_FORMAT_R8G8B8A8_SRGB;
}

static bool graphics_texture_pixel_format(VkFormat format, sulfur_image_pixel_format *pixel_format,
    sulfur_image_color_encoding *color_encoding)
{
    for (size_t i = 0; i < sizeof(graphics_image_formats) / sizeof(*graphics_image_formats); ++i) {
        if (graphics_image_formats[i].linear == format || graphics_image_formats[i].srgb == format) {
            *pixel_format = (sulfur_image_pixel_format)i;
            *color_encoding = graphics_image_formats[i].srgb == format ? SULFUR_IMAGE_COLOR_SRGB :
                SULFUR_IMAGE_COLOR_LINEAR;
            return true;
        }
    }
    return false;
}

sulfur_status sulfur_graphics_texture_get_information(const sulfur_graphics_texture *texture,
    sulfur_graphics_texture_information *info)
{
    if (texture == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *info = (sulfur_graphics_texture_information){
        .width = texture->width,
        .height = texture->height,
        .depth = texture->depth != 0U ? texture->depth : 1U,
        .mip_levels = texture->mip_levels != 0U ? texture->mip_levels : 1U,
        .array_layers = texture->array_layers != 0U ? texture->array_layers : 1U,
        .dimension = SULFUR_GRAPHICS_TEXTURE_2D,
        .premultiplied = texture->premultiplied,
        .initialized = texture->initialized || texture->shadow,
        .allocated_size = texture->allocated_size,
        .revision = texture->revision,
    };
    switch (texture->view_type) {
    case VK_IMAGE_VIEW_TYPE_1D_ARRAY:
        info->array = true;
        info->dimension = SULFUR_GRAPHICS_TEXTURE_1D;
        break;
    case VK_IMAGE_VIEW_TYPE_1D:
        info->dimension = SULFUR_GRAPHICS_TEXTURE_1D;
        break;
    case VK_IMAGE_VIEW_TYPE_3D:
        info->dimension = SULFUR_GRAPHICS_TEXTURE_3D;
        break;
    case VK_IMAGE_VIEW_TYPE_CUBE_ARRAY:
        info->array = true;
        info->dimension = SULFUR_GRAPHICS_TEXTURE_CUBE;
        break;
    case VK_IMAGE_VIEW_TYPE_CUBE:
        info->dimension = SULFUR_GRAPHICS_TEXTURE_CUBE;
        break;
    case VK_IMAGE_VIEW_TYPE_2D_ARRAY:
        info->array = true;
        break;
    default:
        break;
    }
    if (texture->shadow) {
        info->usage = SULFUR_GRAPHICS_TEXTURE_USAGE_DEPTH | SULFUR_GRAPHICS_TEXTURE_USAGE_SAMPLED |
            SULFUR_GRAPHICS_TEXTURE_USAGE_RENDER_TARGET;
        info->pixel_format = SULFUR_IMAGE_RGBA32F;
        info->color_encoding = SULFUR_IMAGE_COLOR_LINEAR;
        return SULFUR_STATUS_SUCCESS;
    }
    if (!graphics_texture_pixel_format(graphics_texture_format(texture), &info->pixel_format, &info->color_encoding)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const VkImageUsageFlags usage = texture->usage;
    info->usage = ((usage & VK_IMAGE_USAGE_SAMPLED_BIT) != 0U ? SULFUR_GRAPHICS_TEXTURE_USAGE_SAMPLED : 0U) |
        ((usage & VK_IMAGE_USAGE_STORAGE_BIT) != 0U && texture->shader_storage ? SULFUR_GRAPHICS_TEXTURE_USAGE_STORAGE : 0U) |
        ((usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) != 0U ? SULFUR_GRAPHICS_TEXTURE_USAGE_RENDER_TARGET : 0U) |
        ((usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) != 0U && texture->owner_target == NULL ?
            SULFUR_GRAPHICS_TEXTURE_USAGE_UPLOAD : 0U) |
        ((usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0U && !texture->block_compressed ?
            SULFUR_GRAPHICS_TEXTURE_USAGE_READBACK : 0U);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status graphics_texture_resolve_read(const sulfur_graphics_texture *texture,
    const sulfur_graphics_texture_region *region, sulfur_graphics_texture_region *resolved,
    sulfur_graphics_texture_read_layout *layout)
{
    sulfur_graphics_texture_information info;
    sulfur_status status = sulfur_graphics_texture_get_information(texture, &info);
    if (status != SULFUR_STATUS_SUCCESS || layout == NULL) {
        return status != SULFUR_STATUS_SUCCESS ? status : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if ((info.usage & SULFUR_GRAPHICS_TEXTURE_USAGE_READBACK) == 0U ||
        (info.pixel_format != SULFUR_IMAGE_RGBA8 && info.pixel_format != SULFUR_IMAGE_RGBA32F)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_graphics_texture_region r = region != NULL ? *region : (sulfur_graphics_texture_region){0};
    if (r.mip_level >= info.mip_levels) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const uint32_t level_width = info.width >> r.mip_level != 0U ? info.width >> r.mip_level : 1U;
    const uint32_t level_height = info.height >> r.mip_level != 0U ? info.height >> r.mip_level : 1U;
    const uint32_t level_depth = info.depth >> r.mip_level != 0U ? info.depth >> r.mip_level : 1U;
    if (r.x >= level_width || r.y >= level_height || r.z >= level_depth || r.first_layer >= info.array_layers) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    r.width = r.width != 0U ? r.width : level_width - r.x;
    r.height = r.height != 0U ? r.height : level_height - r.y;
    r.depth = r.depth != 0U ? r.depth : level_depth - r.z;
    r.layer_count = r.layer_count != 0U ? r.layer_count : info.array_layers - r.first_layer;
    if (r.width > level_width - r.x || r.height > level_height - r.y || r.depth > level_depth - r.z ||
        r.layer_count > info.array_layers - r.first_layer) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t pixel_size = info.pixel_format == SULFUR_IMAGE_RGBA32F ? 4U * sizeof(float) : 4U;
    if (r.width > SIZE_MAX / pixel_size || r.height > SIZE_MAX / (r.width * pixel_size) ||
        r.depth > SIZE_MAX / ((size_t)r.width * pixel_size * r.height) ||
        r.layer_count > SIZE_MAX / ((size_t)r.width * pixel_size * r.height * r.depth)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t row_stride = (size_t)r.width * pixel_size;
    const size_t slice_stride = row_stride * r.height;
    const size_t layer_stride = slice_stride * r.depth;
    *layout = (sulfur_graphics_texture_read_layout){
        .width = r.width, .height = r.height, .depth = r.depth, .layer_count = r.layer_count,
        .pixel_format = info.pixel_format, .color_encoding = info.color_encoding,
        .premultiplied = info.premultiplied, .pixel_size = pixel_size, .row_stride = row_stride,
        .slice_stride = slice_stride, .layer_stride = layer_stride, .byte_count = layer_stride * r.layer_count,
    };
    if (resolved != NULL) {
        *resolved = r;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_texture_get_read_layout(const sulfur_graphics_texture *texture,
    const sulfur_graphics_texture_region *region, sulfur_graphics_texture_read_layout *layout)
{
    return graphics_texture_resolve_read(texture, region, NULL, layout);
}

sulfur_status sulfur_graphics_texture_read(sulfur_graphics_texture *texture,
    const sulfur_graphics_texture_region *region, void *pixels, size_t byte_count)
{
    sulfur_graphics_texture_region r;
    sulfur_graphics_texture_read_layout layout;
    sulfur_status status = graphics_texture_resolve_read(texture, region, &r, &layout);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (pixels == NULL || texture->release_pending) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (byte_count < layout.byte_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (texture->owner_target != NULL && texture->owner_target->frame_active) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (!texture->initialized) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    status = sulfur_graphics_flush_shader_work(texture->context);
    if (status == SULFUR_STATUS_SUCCESS && texture->owner_target != NULL) {
        status = sulfur_graphics_target_wait(texture->owner_target);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_device *sulfur = texture->context->device;
    sulfur_buffer *staging = NULL;
    const sulfur_buffer_description desc = {
        .size = layout.byte_count,
        .usage = SULFUR_BUFFER_TRANSFER_DESTINATION,
        .preference = SULFUR_MEMORY_HOST,
        .required = {.host_visible = true},
        .preferred = {.host_coherent = true},
    };
    status = sulfur_buffer_create_on_device(sulfur, &desc, &staging);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    VkDevice device = sulfur->logical;
    VkResult result = vkResetCommandPool(device, texture->upload_pool, 0U);
    if (result == VK_SUCCESS) {
        const VkCommandBufferBeginInfo begin = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        };
        result = vkBeginCommandBuffer(texture->upload_command, &begin);
    }
    if (result == VK_SUCCESS) {
        const bool volume = texture->view_type == VK_IMAGE_VIEW_TYPE_3D;
        VkImageMemoryBarrier barrier = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = texture->image,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, r.mip_level, 1U,
                volume ? 0U : r.first_layer, volume ? 1U : r.layer_count},
        };
        vkCmdPipelineBarrier(texture->upload_command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, 0U, 0U, NULL, 0U, NULL, 1U, &barrier);
        const VkBufferImageCopy copy = {
            .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, r.mip_level,
                volume ? 0U : r.first_layer, volume ? 1U : r.layer_count},
            .imageOffset = {(int32_t)r.x, (int32_t)r.y, (int32_t)r.z},
            .imageExtent = {r.width, r.height, r.depth},
        };
        vkCmdCopyImageToBuffer(texture->upload_command, texture->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            staging->handle, 1U, &copy);
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier(texture->upload_command, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0U, 0U, NULL, 0U, NULL, 1U, &barrier);
        result = vkEndCommandBuffer(texture->upload_command);
    }
    if (result == VK_SUCCESS) {
        result = vkResetFences(device, 1U, &texture->upload_fence);
    }
    if (result == VK_SUCCESS) {
        const VkSubmitInfo submit = {
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .commandBufferCount = 1U,
            .pCommandBuffers = &texture->upload_command,
        };
        result = sulfur_device_queue_submit(sulfur, 1U, &submit, texture->upload_fence);
    }
    if (result == VK_SUCCESS) {
        result = sulfur_device_wait_fences(sulfur, 1U, &texture->upload_fence, VK_TRUE, UINT64_MAX);
    }
    status = sulfur_vk_status(result);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_buffer_read(staging, 0U, pixels, layout.byte_count);
    }
    sulfur_buffer_destroy(staging);
    return status;
}

sulfur_status sulfur_graphics_texture_read_image(sulfur_graphics_texture *texture,
    const sulfur_graphics_texture_region *region, sulfur_image_pixel_format format,
    sulfur_image_color_encoding color_encoding, sulfur_image **image)
{
    if (image == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *image = NULL;
    sulfur_graphics_texture_read_layout layout;
    sulfur_status status = graphics_texture_resolve_read(texture, region, NULL, &layout);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (layout.depth != 1U || layout.layer_count != 1U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    uint8_t *pixels = malloc(layout.byte_count);
    if (pixels == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    status = sulfur_graphics_texture_read(texture, region, pixels, layout.byte_count);
    const size_t pixel_count = (size_t)layout.width * layout.height;
    if (status == SULFUR_STATUS_SUCCESS && layout.premultiplied) {
        if (layout.pixel_format == SULFUR_IMAGE_RGBA8 && layout.color_encoding == SULFUR_IMAGE_COLOR_SRGB) {
            graphics_unpremultiply_rgba8(pixels, pixel_count);
        } else if (layout.pixel_format == SULFUR_IMAGE_RGBA8) {
            for (size_t i = 0U; i < pixel_count; ++i) {
                const uint8_t alpha = pixels[i * 4U + 3U];
                for (size_t c = 0U; c < 3U; ++c) {
                    pixels[i * 4U + c] = alpha == 0U ? 0U :
                        (uint8_t)(pixels[i * 4U + c] * 255U / alpha > 255U ? 255U : pixels[i * 4U + c] * 255U / alpha);
                }
            }
        } else {
            float *values = (float *)(void *)pixels;
            for (size_t i = 0U; i < pixel_count; ++i) {
                const float alpha = values[i * 4U + 3U];
                for (size_t c = 0U; c < 3U; ++c) {
                    values[i * 4U + c] = alpha != 0.0f ? values[i * 4U + c] / alpha : 0.0f;
                }
            }
        }
    }
    sulfur_image *native = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_image_information info = {.width = layout.width, .height = layout.height, .stride = layout.row_stride,
            .byte_count = layout.byte_count, .pixel_format = layout.pixel_format,
            .alpha_mode = SULFUR_IMAGE_ALPHA_STRAIGHT, .color_encoding = layout.color_encoding};
        const sulfur_image_limits limits = {.max_dimension = UINT32_MAX, .max_pixels = UINT64_MAX,
            .max_decoded_bytes = SIZE_MAX};
        status = sulfur_image_create(&info, pixels, &limits, &native);
    }
    free(pixels);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (format == layout.pixel_format && color_encoding == layout.color_encoding) {
        *image = native;
        return SULFUR_STATUS_SUCCESS;
    }
    status = sulfur_image_convert(native, format, color_encoding, image);
    sulfur_image_destroy(native);
    return status;
}

static sulfur_status graphics_convert_target_to_straight(
    sulfur_graphics_target *source, uint32_t width, uint32_t height,
    sulfur_graphics_target **converted)
{
    *converted = NULL;
    sulfur_graphics_target *temp = NULL;
    sulfur_status status = sulfur_graphics_offscreen_target_create(
        source->context, width, height, &temp);
    if (status == SULFUR_STATUS_SUCCESS) {
        temp->offscreen_texture->premultiplied = false;
        status = sulfur_graphics_begin(temp, width, height, 1U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_masked(temp, 0.0f, 0.0f, (float)width, (float)height,
            source->offscreen_texture, SULFUR_GRAPHICS_FILTER_NEAREST,
            NULL, SULFUR_GRAPHICS_FILTER_NEAREST, SULFUR_GRAPHICS_MASK_ALPHA, 1.0f);
        if (status == SULFUR_STATUS_SUCCESS) {
            struct sulfur_graphics_draw *draw = &temp->draws[temp->draw_count - 1U];
            draw->composite_mode = 4U;
            draw->composite_replace = true;
        }
        sulfur_status end = sulfur_graphics_end(temp);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_target_wait(temp);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_target_destroy(temp);
        return status;
    }
    *converted = temp;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_texture_copy_from_target(
    sulfur_graphics_texture *texture, sulfur_graphics_image_region region,
    sulfur_graphics_target *source)
{
    if (texture == NULL || source == NULL || texture->owner_target != NULL || texture->hdr || source->shadow_atlas ||
        !source->offscreen || source->offscreen_texture == NULL ||
        source->offscreen_texture->hdr ||
        texture->context != source->context || region.width == 0U ||
        region.height == 0U || region.x >= texture->width ||
        region.y >= texture->height ||
        region.width > texture->width - region.x ||
        region.height > texture->height - region.y ||
        region.width > source->extent.width ||
        region.height > source->extent.height) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (texture->authored_levels) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (source->frame_active || texture->frame_references != 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_status status = sulfur_graphics_target_wait(source);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_graphics_target *converted = NULL;
    sulfur_graphics_target *copy_source = source;
    if (!texture->premultiplied && source->offscreen_texture->premultiplied) {
        status = graphics_convert_target_to_straight(source, region.width,
            region.height, &converted);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        copy_source = converted;
    }
    sulfur_device *sulfur = texture->context->device;
    VkDevice device = sulfur->logical;
    VkResult result = vkResetCommandPool(device, texture->upload_pool, 0U);
    if (result == VK_SUCCESS) {
        VkCommandBufferBeginInfo begin = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
        };
        result = vkBeginCommandBuffer(texture->upload_command, &begin);
    }
    if (result == VK_SUCCESS) {
        VkImageMemoryBarrier barriers[2] = {
            {
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                .srcAccessMask = VK_ACCESS_SHADER_READ_BIT,
                .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
                .oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = copy_source->offscreen_texture->image,
                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U},
            },
            {
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                .srcAccessMask = texture->initialized ? VK_ACCESS_SHADER_READ_BIT : 0U,
                .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                .oldLayout = texture->initialized
                    ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                    : VK_IMAGE_LAYOUT_UNDEFINED,
                .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = texture->image,
                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U},
            },
        };
        vkCmdPipelineBarrier(texture->upload_command,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, 0U, 0U, NULL, 0U, NULL,
            2U, barriers);
        VkImageCopy copy = {
            .srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 0U, 1U},
            .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 0U, 1U},
            .dstOffset = {(int32_t)region.x, (int32_t)region.y, 0},
            .extent = {region.width, region.height, 1U},
        };
        vkCmdCopyImage(texture->upload_command,
            copy_source->offscreen_texture->image,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, texture->image,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1U, &copy);
        barriers[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barriers[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barriers[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barriers[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barriers[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barriers[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barriers[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barriers[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier(texture->upload_command,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0U, 0U, NULL, 0U, NULL,
            2U, barriers);
        result = vkEndCommandBuffer(texture->upload_command);
    }
    if (result == VK_SUCCESS) {
        result = vkResetFences(device, 1U, &texture->upload_fence);
    }
    if (result == VK_SUCCESS) {
        VkSubmitInfo submit = {
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .commandBufferCount = 1U,
            .pCommandBuffers = &texture->upload_command,
        };
        result = sulfur_device_queue_submit(sulfur, 1U, &submit, texture->upload_fence);
        if (result == VK_SUCCESS) {
            result = sulfur_device_wait_fences(sulfur, 1U, &texture->upload_fence, VK_TRUE, UINT64_MAX);
        }
    }
    status = sulfur_vk_status(result);
    if (status == SULFUR_STATUS_SUCCESS) {
        texture->initialized = true;
        texture->revision = ++texture->context->resource_revision;
        graphics_texture_invalidate(texture);
    }
    sulfur_graphics_target_destroy(converted);
    return status;
}

sulfur_status sulfur_graphics_target_resize(sulfur_graphics_target *target,
                                            uint32_t width, uint32_t height)
{
    if (target == NULL || width == 0U || height == 0U ||
        width > INT32_MAX || height > INT32_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!target->offscreen) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (target->frame_active ||
        (target->offscreen_texture != NULL &&
         target->offscreen_texture->frame_references != 0U)) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (target->offscreen_texture != NULL &&
        target->extent.width == width && target->extent.height == height) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (target->offscreen_texture == NULL) {
        sulfur_status wait_status = sulfur_graphics_target_wait(target);
        if (wait_status != SULFUR_STATUS_SUCCESS) {
            return wait_status;
        }
    } else {
        VkResult result = sulfur_device_queue_wait_idle(target->context->device);
        if (result != VK_SUCCESS) {
            return sulfur_vk_status(result);
        }
    }
    if (target->shadow_atlas) {
        sulfur_graphics_target replacement = {
            .context = target->context, .shadow_atlas = true, .shadow_max_bytes = target->shadow_max_bytes,
        };
        sulfur_status status = graphics_make_shadow_resources(&replacement, width, height);
        if (status != SULFUR_STATUS_SUCCESS) {
            graphics_destroy_swapchain(&replacement);
            if (replacement.offscreen_texture != NULL) {
                graphics_texture_cleanup(replacement.offscreen_texture);
            }
            return status;
        }
        graphics_destroy_swapchain(target);
        if (target->offscreen_texture != NULL) {
            graphics_texture_cleanup(target->offscreen_texture);
        }
        target->offscreen_texture = replacement.offscreen_texture;
        target->offscreen_texture->owner_target = target;
        target->framebuffers = replacement.framebuffers;
        target->image_count = replacement.image_count;
        target->depth_view = replacement.depth_view;
        target->depth_image = replacement.depth_image;
        target->depth_memory = replacement.depth_memory;
        target->depth_format = replacement.depth_format;
        target->depth_copyable = replacement.depth_copyable;
        target->depth_allocated_size = replacement.depth_allocated_size;
        target->render_pass = replacement.render_pass;
        target->extent = replacement.extent;
        target->shadow_region_count = 0U;
        return SULFUR_STATUS_SUCCESS;
    }
    graphics_destroy_swapchain(target);
    if (target->offscreen_texture != NULL) {
        graphics_texture_cleanup(target->offscreen_texture);
        target->offscreen_texture = NULL;
    }
    return graphics_make_offscreen_resources(target, width, height);
}

static void graphics_reclaim_textures(sulfur_graphics_texture **head,
                                      sulfur_graphics_texture *stop)
{
    while (*head != stop) {
        sulfur_graphics_texture *texture = *head;
        *head = texture->deferred_next;
        --texture->context->texture_count;
        graphics_texture_cleanup(texture);
    }
}

static void graphics_reclaim_in_flight(sulfur_graphics_target *target)
{
    graphics_reclaim_textures(&target->in_flight_textures, NULL);
}

void sulfur_graphics_target_reclaim_deferred(
    sulfur_graphics_target *target, sulfur_graphics_texture *stop)
{
    graphics_reclaim_textures(&target->deferred_textures, stop);
}

void sulfur_graphics_target_defer_texture_destroy(
    sulfur_graphics_target *target, sulfur_graphics_texture *texture)
{
    texture->frame_owned = true;
    texture->deferred_next = target->deferred_textures;
    target->deferred_textures = texture;
}

static void graphics_release_geometry_reference(sulfur_graphics_geometry *geometry)
{
    if (--geometry->frame_references == 0U && geometry->release_pending) {
        sulfur_graphics_geometry_release(geometry);
    }
}

static void graphics_release_texture_reference(sulfur_graphics_texture *texture)
{
    if (--texture->frame_references == 0U && texture->release_pending) {
        texture->frame_owned = false;
        sulfur_graphics_texture_release(texture);
    }
}

void sulfur_graphics_release_draws_from(sulfur_graphics_target *target, size_t first)
{
    for (size_t i = first; i < target->draw_count; ++i) {
        if (target->draws[i].shader != NULL) {
            graphics_shader_unref(target->draws[i].shader, &target->draws[i].shader_inputs);
        }
        if (target->draws[i].geometry != NULL) {
            graphics_release_geometry_reference(target->draws[i].geometry);
        }
        if (target->draws[i].texture != NULL) {
            graphics_release_texture_reference(target->draws[i].texture);
        }
        if (target->draws[i].texture2 != NULL) {
            graphics_release_texture_reference(target->draws[i].texture2);
        }
        if (target->draws[i].use_material) {
            for (size_t j = 0U; j < SULFUR_GRAPHICS_MATERIAL_REFERENCE_COUNT; ++j) {
                sulfur_graphics_texture *map = target->draws[i].material_maps[j].texture;
                if (map != NULL) {
                    graphics_release_texture_reference(map);
                }
            }
        }
    }
    target->draw_count = first;
}

bool sulfur_graphics_target_has_active_frame(const sulfur_graphics_target *target)
{
    return target != NULL && target->frame_active;
}

void sulfur_graphics_target_cancel_frame(sulfur_graphics_target *target)
{
    if (target == NULL) {
        return;
    }
    target->frame_active = false;
    target->state_count = 0U;
    target->active_pane = NULL;
    sulfur_graphics_release_draws_from(target, 0U);
    sulfur_graphics_target_reclaim_deferred(target, NULL);
}

bool sulfur_graphics_target_cancel_stale_frame(sulfur_graphics_target *target,
    uint32_t width, uint32_t height, float scale)
{
    if (!sulfur_graphics_target_has_active_frame(target) ||
        (target->width == width && target->height == height && target->scale == scale)) {
        return false;
    }
    sulfur_graphics_target_cancel_frame(target);
    return true;
}

sulfur_status sulfur_graphics_target_destroy_checked(sulfur_graphics_target **owner)
{
    sulfur_graphics_target *target = *owner;
    if (target == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (target->offscreen_texture != NULL && target->offscreen_texture->frame_references != 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_graphics_context *context = target->context;
    VkDevice device = context->device->logical;
    graphics_trace_wsi(target, "destroy-wait", UINT32_MAX, VK_SUCCESS);
    VkResult result = VK_SUCCESS;
    if (target->acquire_pending) {
        result = sulfur_device_wait_fences(target->context->device, 1U, &target->acquire_fence, VK_TRUE, UINT64_MAX);
    }
    if (result == VK_SUCCESS &&
        (target->offscreen_texture != NULL || (!target->offscreen && !context->device->present_fences))) {
        result = graphics_wait_for_release(context);
    } else if (result == VK_SUCCESS && target->fence_submitted) {
        result = sulfur_device_wait_fences(target->context->device, 1U, &target->fence, VK_TRUE, UINT64_MAX);
    }
    if (result == VK_SUCCESS) {
        result = graphics_finish_presentations(target->context->device, target->image_count,
            target->present_fences, target->presented, true);
    }
    if (result == VK_SUCCESS || result == VK_ERROR_DEVICE_LOST) {
        VkResult retired = graphics_reclaim_retired(target, true, result == VK_ERROR_DEVICE_LOST);
        if (retired == VK_ERROR_DEVICE_LOST) {
            (void)graphics_reclaim_retired(target, true, true);
        }
        if (result == VK_SUCCESS) {
            result = retired;
        }
    }
    if (result != VK_SUCCESS && result != VK_ERROR_DEVICE_LOST) {
        graphics_trace_wsi(target, "destroy-blocked", UINT32_MAX, result);
        return sulfur_vk_status(result);
    }
    graphics_trace_wsi(target, "destroy-resources", UINT32_MAX, result);
    sulfur_graphics_target_cancel_frame(target);
    graphics_reclaim_in_flight(target);
    graphics_destroy_swapchain(target);
    if (target->post_lut != NULL) {
        graphics_release_texture_reference(target->post_lut);
        target->post_lut = NULL;
    }
    if (target->offscreen_texture != NULL) {
        graphics_texture_cleanup(target->offscreen_texture);
        target->offscreen_texture = NULL;
    }
    sulfur_buffer_destroy(target->primitives_buffer);
    sulfur_buffer_destroy(target->edges_buffer);
    sulfur_buffer_destroy(target->aux_buffer);
    if (target->fence != VK_NULL_HANDLE) {
        vkDestroyFence(device, target->fence, NULL);
    }
    if (target->acquire_fence != VK_NULL_HANDLE) {
        vkDestroyFence(device, target->acquire_fence, NULL);
    }
    if (target->acquired != VK_NULL_HANDLE) {
        vkDestroySemaphore(device, target->acquired, NULL);
    }
    if (target->command_pool != VK_NULL_HANDLE) {
        vkDestroyCommandPool(device, target->command_pool, NULL);
    }
    if (target->material_descriptor_pool != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device, target->material_descriptor_pool, NULL);
    }
    if (target->descriptor_pool != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device, target->descriptor_pool, NULL);
    }
    if (target->descriptor_layout != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(device, target->descriptor_layout, NULL);
    }
    vkDestroyDescriptorPool(device, target->material_pack_pool, NULL);
    sulfur_buffer_destroy(target->packed_material);
    free(target->material_pack_jobs);
    free(target->primitives);
    free(target->edges);
    free(target->aux);
    free(target->aux_tags);
    free(target->draws);
    free(target->pane_segments);
    free(target->states);
    free(target->shadow_regions);
    free(target->shadow_updates);
    free(target->text_cache.text);
    free(target->text_cache.primitives);
    free(target->text_cache.edges);
    if (target->registered) {
        --context->target_count;
    }
    sulfur_memory_budget_release(target->budget, 0U);
    free(target);
    *owner = NULL;
    return sulfur_vk_status(result);
}

void sulfur_graphics_target_destroy(sulfur_graphics_target *target)
{
    sulfur_status status = sulfur_graphics_target_destroy_checked(&target);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Sulfur Graphics target cleanup failed: %s\n", sulfur_status_string(status));
    }
}

sulfur_status sulfur_graphics_target_wait(sulfur_graphics_target *target)
{
    if (target == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (target->frame_active) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (target->failure_status != SULFUR_STATUS_SUCCESS) {
        return target->failure_status;
    }
    VkResult result = sulfur_device_wait_fences(target->context->device,
                                      1U, &target->fence, VK_TRUE, UINT64_MAX);
    if (result == VK_SUCCESS) {
        graphics_reclaim_in_flight(target);
    }
    return sulfur_vk_status(result);
}

static sulfur_status graphics_reserve(void **data, size_t *capacity, size_t count,
                                      size_t element_size)
{
    if (count <= *capacity) {
        return SULFUR_STATUS_SUCCESS;
    }
    size_t size = *capacity == 0U ? 32U : *capacity;
    while (size < count) {
        if (size > SIZE_MAX / 2U) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        size *= 2U;
    }
    if (size > SIZE_MAX / element_size) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    void *replacement = realloc(*data, size * element_size);
    if (replacement == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *data = replacement;
    *capacity = size;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_graphics_unwatch_textures(struct sulfur_graphics_texture_watcher **watchers)
{
    if (watchers == NULL) {
        return;
    }
    while (*watchers != NULL) {
        struct sulfur_graphics_texture_watcher *watcher = *watchers;
        *watchers = watcher->owner_next;
        struct sulfur_graphics_texture_watcher **link = &watcher->texture->watchers;
        while (*link != NULL && *link != watcher) {
            link = &(*link)->texture_next;
        }
        if (*link == watcher) {
            *link = watcher->texture_next;
        }
        free(watcher);
    }
}

sulfur_status sulfur_graphics_watch_draw_textures(sulfur_graphics_target *target,
    size_t draw_start, struct sulfur_graphics_texture_watcher **watchers,
    void *owner, void (*invalidate)(void *owner))
{
    if (target == NULL || watchers == NULL || owner == NULL || invalidate == NULL ||
        draw_start > target->draw_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = draw_start; i < target->draw_count; ++i) {
        const struct sulfur_graphics_draw *draw = &target->draws[i];
        sulfur_graphics_texture *textures[2U + SULFUR_GRAPHICS_MATERIAL_REFERENCE_COUNT + SULFUR_GRAPHICS_SHADER_TEXTURES] = {
            draw->texture, draw->texture2,
        };
        size_t count = 2U;
        if (draw->shader != NULL) {
            for (uint32_t j = 0U; j < draw->shader->texture_count; ++j) {
                textures[count++] = draw->shader_inputs.textures[j].texture;
            }
        }
        if (draw->use_material) {
            for (size_t map = 0U; map < SULFUR_GRAPHICS_MATERIAL_REFERENCE_COUNT; ++map) {
                textures[count++] = draw->material_maps[map].texture;
            }
        }
        for (size_t t = 0U; t < count; ++t) {
            sulfur_graphics_texture *texture = textures[t];
            if (texture == NULL || texture->frame_owned) {
                continue;
            }
            bool found = false;
            for (struct sulfur_graphics_texture_watcher *watcher = *watchers;
                 watcher != NULL; watcher = watcher->owner_next) {
                if (watcher->texture == texture) {
                    found = true;
                    break;
                }
            }
            if (found) {
                continue;
            }
            struct sulfur_graphics_texture_watcher *watcher = calloc(1U, sizeof(*watcher));
            if (watcher == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            *watcher = (struct sulfur_graphics_texture_watcher){
                .texture = texture, .owner = owner, .invalidate = invalidate,
                .texture_next = texture->watchers, .owner_next = *watchers,
            };
            texture->watchers = watcher;
            *watchers = watcher;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

struct sulfur_graphics_command_list {
    struct sulfur_graphics_pane_cache cache;
};

static void graphics_release_draw_textures(struct sulfur_graphics_draw *draw)
{
    if (draw->texture != NULL) {
        graphics_release_texture_reference(draw->texture);
    }
    if (draw->texture2 != NULL) {
        graphics_release_texture_reference(draw->texture2);
    }
    if (draw->shader != NULL) {
        for (uint32_t j = 0U; j < draw->shader->texture_count; ++j) {
            if (draw->shader_inputs.textures[j].texture != NULL) {
                graphics_release_texture_reference(draw->shader_inputs.textures[j].texture);
            }
        }
    }
    if (draw->use_material) {
        for (size_t map = 0U; map < SULFUR_GRAPHICS_MATERIAL_REFERENCE_COUNT; ++map) {
            if (draw->material_maps[map].texture != NULL) {
                graphics_release_texture_reference(draw->material_maps[map].texture);
            }
        }
    }
}

void sulfur_graphics_pane_cache_destroy(struct sulfur_graphics_pane_cache *cache)
{
    if (cache == NULL) {
        return;
    }
    for (size_t i = 0U; i < cache->draw_count; ++i) {
        if (cache->retain_textures) {
            graphics_release_draw_textures(&cache->draws[i]);
        }
        if (cache->draws[i].shader != NULL) {
            --cache->draws[i].shader->references;
        }
        if (cache->draws[i].geometry != NULL) {
            graphics_release_geometry_reference(cache->draws[i].geometry);
        }
    }
    free(cache->primitives);
    free(cache->edges);
    free(cache->aux);
    free(cache->aux_tags);
    free(cache->draws);
    free(cache);
}

enum {
    SULFUR_AUX_TAG_PLAIN = 0U,
    SULFUR_AUX_TAG_ORIGIN_ZW = 1U,
    SULFUR_AUX_TAG_CLIP_HDR = 2U,
    SULFUR_AUX_TAG_CLIP_RECT = 3U,
    SULFUR_AUX_TAG_CLIP_SHAPE = 4U,
    SULFUR_AUX_TAG_PATTERN_ROW = 5U,
};

static sulfur_status graphics_snapshot_capture_range(sulfur_graphics_target *target,
    size_t primitive_start, size_t primitive_end,
    size_t edge_start, size_t edge_end,
    size_t aux_start, size_t aux_end,
    size_t draw_start, size_t draw_end,
    int32_t x, int32_t y, uint32_t width, uint32_t height,
    bool retain_textures, bool full_frame,
    struct sulfur_graphics_pane_cache *created)
{
    for (size_t i = draw_start; i < draw_end; ++i) {
        const struct sulfur_graphics_draw *draw = &target->draws[i];
        if (draw->native_record != NULL) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if ((draw->geometry != NULL && draw->geometry->release_pending) ||
            (draw->texture != NULL && draw->texture->frame_owned) ||
            (draw->texture2 != NULL && draw->texture2->frame_owned)) {
            return SULFUR_STATUS_RESOURCE_BUSY;
        }
        if (draw->shader != NULL) {
            for (uint32_t j = 0U; j < draw->shader->texture_count; ++j) {
                if (draw->shader_inputs.textures[j].texture->frame_owned) {
                    return SULFUR_STATUS_RESOURCE_BUSY;
                }
            }
        }
        if (draw->use_material) {
            for (size_t map = 0U; map < SULFUR_GRAPHICS_MATERIAL_REFERENCE_COUNT; ++map) {
                if (draw->material_maps[map].texture != NULL &&
                    draw->material_maps[map].texture->frame_owned) {
                    return SULFUR_STATUS_RESOURCE_BUSY;
                }
            }
        }
    }
    created->primitive_count = primitive_end - primitive_start;
    created->edge_count = edge_end - edge_start;
    created->aux_count = aux_end - aux_start;
    created->draw_count = draw_end - draw_start;
    created->x = x;
    created->y = y;
    created->pane_width = width;
    created->pane_height = height;
    created->frame_width = target->width;
    created->frame_height = target->height;
    created->scale = target->scale;
    created->retain_textures = retain_textures;
    created->full_frame = full_frame;
    if (created->primitive_count != 0U) {
        created->primitives = malloc(created->primitive_count * sizeof(*created->primitives));
    }
    if (created->edge_count != 0U) {
        created->edges = malloc(created->edge_count * sizeof(*created->edges));
    }
    if (created->aux_count != 0U) {
        created->aux = malloc(created->aux_count * sizeof(*created->aux));
        created->aux_tags = malloc(created->aux_count * sizeof(*created->aux_tags));
    }
    if (created->draw_count != 0U) {
        created->draws = malloc(created->draw_count * sizeof(*created->draws));
    }
    if ((created->primitive_count != 0U && created->primitives == NULL) ||
        (created->edge_count != 0U && created->edges == NULL) ||
        (created->aux_count != 0U && (created->aux == NULL || created->aux_tags == NULL)) ||
        (created->draw_count != 0U && created->draws == NULL)) {
        created->draw_count = 0U;
        free(created->primitives);
        free(created->edges);
        free(created->aux);
        free(created->aux_tags);
        free(created->draws);
        *created = (struct sulfur_graphics_pane_cache){0};
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (created->primitive_count != 0U) {
        memcpy(created->primitives, target->primitives + primitive_start,
               created->primitive_count * sizeof(*created->primitives));
        for (size_t i = 0U; i < created->primitive_count; ++i) {
            if ((uint32_t)created->primitives[i].extra[0] == 3U) {
                created->primitives[i].detail[0] -= (float)edge_start;
            }
            if (created->primitives[i].extra[2] > 0.5f) {
                created->primitives[i].extra[2] -= (float)aux_start;
            }
            if (created->primitives[i].extra[3] > 0.5f) {
                created->primitives[i].extra[3] -= (float)aux_start;
            }
        }
    }
    if (created->edge_count != 0U) {
        memcpy(created->edges, target->edges + edge_start,
               created->edge_count * sizeof(*created->edges));
    }
    if (created->aux_count != 0U) {
        memcpy(created->aux, target->aux + aux_start,
               created->aux_count * sizeof(*created->aux));
        memcpy(created->aux_tags, target->aux_tags + aux_start,
               created->aux_count * sizeof(*created->aux_tags));
        for (size_t i = 0U; i < created->aux_count; ++i) {
            if (created->aux_tags[i] == SULFUR_AUX_TAG_CLIP_HDR &&
                created->aux[i].v[1] > 0.5f) {
                created->aux[i].v[1] -= (float)aux_start;
            } else if (created->aux_tags[i] == SULFUR_AUX_TAG_CLIP_SHAPE) {
                created->aux[i].v[0] -= (float)edge_start;
                if (created->aux[i].v[3] > 0.5f) {
                    created->aux[i].v[3] -= (float)aux_start;
                }
            }
        }
    }
    if (created->draw_count != 0U) {
        memcpy(created->draws, target->draws + draw_start,
               created->draw_count * sizeof(*created->draws));
        for (size_t i = 0U; i < created->draw_count; ++i) {
            struct sulfur_graphics_draw *draw = &created->draws[i];
            draw->primitive_end -= (uint32_t)primitive_start;
            if (draw->use_material) {
                draw->aux_offset -= (uint32_t)aux_start;
            }
            if (draw->composite_mode != 0U) {
                draw->aux_offset -= (uint32_t)aux_start;
                if (draw->clip_head != 0U) {
                    draw->clip_head -= (uint32_t)aux_start;
                }
            }
            if (draw->geometry != NULL) {
                ++draw->geometry->frame_references;
            }
            if (draw->shader != NULL) {
                ++draw->shader->references;
                if (retain_textures) {
                    for (uint32_t j = 0U; j < draw->shader->texture_count; ++j) {
                        if (draw->shader_inputs.textures[j].texture != NULL) {
                            ++draw->shader_inputs.textures[j].texture->frame_references;
                        }
                    }
                }
            }
            if (retain_textures) {
                if (draw->texture != NULL) {
                    ++draw->texture->frame_references;
                }
                if (draw->texture2 != NULL) {
                    ++draw->texture2->frame_references;
                }
                if (draw->use_material) {
                    for (size_t map = 0U; map < SULFUR_GRAPHICS_MATERIAL_REFERENCE_COUNT; ++map) {
                        if (draw->material_maps[map].texture != NULL) {
                            ++draw->material_maps[map].texture->frame_references;
                        }
                    }
                }
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_pane_cache_capture(sulfur_graphics_target *target,
    struct sulfur_graphics_pane_cache **cache)
{
    if (target == NULL || cache == NULL || target->pane_segment_count == 0U ||
        target->active_pane != NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *cache = NULL;
    const struct sulfur_graphics_pane_segment *segment =
        &target->pane_segments[target->pane_segment_count - 1U];
    struct sulfur_graphics_pane_cache *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = graphics_snapshot_capture_range(target,
        segment->primitive_start, segment->primitive_end,
        segment->edge_start, segment->edge_end,
        segment->aux_start, segment->aux_end,
        segment->draw_start, segment->draw_end,
        segment->x, segment->y, segment->width, segment->height,
        false, false, created);
    if (status == SULFUR_STATUS_RESOURCE_BUSY || status == SULFUR_STATUS_UNSUPPORTED) {
        free(created);
        return SULFUR_STATUS_SUCCESS;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        return status;
    }
    *cache = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_pane_cache_replay(sulfur_graphics_target *target,
    const struct sulfur_graphics_pane_cache *cache)
{
    if (target == NULL || cache == NULL || !target->frame_active ||
        target->width == 0U || target->height == 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (!cache->full_frame &&
        (target->active_pane == NULL || target->width != cache->frame_width ||
         target->height != cache->frame_height || target->scale != cache->scale ||
         (uint32_t)target->pane_size[0] != cache->pane_width ||
         (uint32_t)target->pane_size[1] != cache->pane_height ||
         ((cache->x < 0 || cache->y < 0 ||
           (int64_t)cache->x + cache->pane_width > cache->frame_width ||
           (int64_t)cache->y + cache->pane_height > cache->frame_height) &&
          (target->pane_origin[0] != (float)cache->x ||
           target->pane_origin[1] != (float)cache->y)))) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    size_t primitive_start = target->primitive_count;
    size_t edge_start = target->edge_count;
    size_t aux_start = target->aux_count;
    size_t draw_start = target->draw_count;
    if (cache->primitive_count > UINT32_MAX - primitive_start ||
        cache->edge_count > SIZE_MAX - edge_start ||
        cache->aux_count > 16777215U || aux_start > 16777215U - cache->aux_count ||
        cache->draw_count > SIZE_MAX - draw_start) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_status status = graphics_reserve((void **)&target->primitives,
        &target->primitive_capacity, primitive_start + cache->primitive_count,
        sizeof(*target->primitives));
    if (status == SULFUR_STATUS_SUCCESS) {
        status = graphics_reserve((void **)&target->edges,
            &target->edge_capacity, edge_start + cache->edge_count,
            sizeof(*target->edges));
    }
    if (status == SULFUR_STATUS_SUCCESS && cache->aux_count > 0U) {
        size_t old_cap = target->aux_capacity;
        status = graphics_reserve((void **)&target->aux,
            &target->aux_capacity, aux_start + cache->aux_count,
            sizeof(*target->aux));
        if (status == SULFUR_STATUS_SUCCESS && target->aux_capacity != old_cap) {
            uint8_t *grown_tags = realloc(target->aux_tags, target->aux_capacity);
            if (grown_tags == NULL) {
                target->aux_capacity = old_cap;
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            target->aux_tags = grown_tags;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = graphics_reserve((void **)&target->draws,
            &target->draw_capacity, draw_start + cache->draw_count,
            sizeof(*target->draws));
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const float origin_x = target->active_pane != NULL ? target->pane_origin[0] : 0.0f;
    const float origin_y = target->active_pane != NULL ? target->pane_origin[1] : 0.0f;
    const float ratio = (cache->full_frame && cache->scale > 0.0f && target->scale > 0.0f)
        ? target->scale / cache->scale : 1.0f;
    const float shift_x = (origin_x - (float)cache->x) * target->scale;
    const float shift_y = (origin_y - (float)cache->y) * target->scale;
    const float *active_clip = target->active_pane != NULL ? target->pane_clip : target->clip;
    for (size_t i = 0U; i < cache->primitive_count; ++i) {
        struct sulfur_graphics_primitive *primitive =
            &target->primitives[primitive_start + i];
        *primitive = cache->primitives[i];
        primitive->bounds[0] = primitive->bounds[0] * ratio + shift_x;
        primitive->bounds[1] = primitive->bounds[1] * ratio + shift_y;
        if ((uint32_t)primitive->extra[0] >= 2U) {
            primitive->bounds[2] = primitive->bounds[2] * ratio + shift_x;
            primitive->bounds[3] = primitive->bounds[3] * ratio + shift_y;
        } else {
            primitive->bounds[2] *= ratio;
            primitive->bounds[3] *= ratio;
        }
        primitive->clip[0] = fmaxf(active_clip[0], primitive->clip[0] * ratio + shift_x);
        primitive->clip[1] = fmaxf(active_clip[1], primitive->clip[1] * ratio + shift_y);
        primitive->clip[2] = fminf(active_clip[2], primitive->clip[2] * ratio + shift_x);
        primitive->clip[3] = fminf(active_clip[3], primitive->clip[3] * ratio + shift_y);
        if ((uint32_t)primitive->extra[0] == 3U) {
            primitive->detail[0] += (float)edge_start;
        }
        if (primitive->extra[2] > 0.5f) {
            primitive->extra[2] += (float)aux_start;
        }
        if (primitive->extra[3] > 0.5f) {
            primitive->extra[3] += (float)aux_start;
        }
    }
    for (size_t i = 0U; i < cache->edge_count; ++i) {
        struct sulfur_graphics_edge *edge = &target->edges[edge_start + i];
        *edge = cache->edges[i];
        edge->x1 = edge->x1 * ratio + shift_x;
        edge->y1 = edge->y1 * ratio + shift_y;
        edge->x2 = edge->x2 * ratio + shift_x;
        edge->y2 = edge->y2 * ratio + shift_y;
    }
    for (size_t i = 0U; i < cache->aux_count; ++i) {
        struct sulfur_graphics_aux_vec4 *av = &target->aux[aux_start + i];
        uint8_t tag = cache->aux_tags[i];
        *av = cache->aux[i];
        target->aux_tags[aux_start + i] = tag;
        if (tag == SULFUR_AUX_TAG_ORIGIN_ZW) {
            av->v[2] = av->v[2] * ratio + shift_x;
            av->v[3] = av->v[3] * ratio + shift_y;
        } else if (tag == SULFUR_AUX_TAG_CLIP_HDR && av->v[1] > 0.5f) {
            av->v[1] += (float)aux_start;
        } else if (tag == SULFUR_AUX_TAG_CLIP_RECT) {
            av->v[0] = av->v[0] * ratio + shift_x;
            av->v[1] = av->v[1] * ratio + shift_y;
            av->v[2] = av->v[2] * ratio + shift_x;
            av->v[3] = av->v[3] * ratio + shift_y;
        } else if (tag == SULFUR_AUX_TAG_CLIP_SHAPE) {
            av->v[0] += (float)edge_start;
            if (av->v[3] > 0.5f) {
                av->v[3] += (float)aux_start;
            }
        } else if (tag == SULFUR_AUX_TAG_PATTERN_ROW) {
            av->v[0] /= ratio;
            av->v[1] /= ratio;
            av->v[2] -= av->v[0] * shift_x + av->v[1] * shift_y;
        }
    }
    sulfur_mat4f movement = sulfur_transform_translation_f32((sulfur_vec3f){
        2.0f * (origin_x - (float)cache->x) / (float)target->width,
        2.0f * (origin_y - (float)cache->y) / (float)target->height, 0.0f});
    for (size_t i = 0U; i < cache->draw_count; ++i) {
        struct sulfur_graphics_draw *draw = &target->draws[draw_start + i];
        *draw = cache->draws[i];
        draw->primitive_end += (uint32_t)primitive_start;
        if ((draw->geometry != NULL || draw->shader != NULL) &&
            (origin_x != (float)cache->x || origin_y != (float)cache->y)) {
            draw->transform = sulfur_transform_compose_f32(movement, draw->transform);
        }
        if (draw->shader != NULL) {
            draw->composite_rect[0] = draw->composite_rect[0] * ratio + shift_x;
            draw->composite_rect[1] = draw->composite_rect[1] * ratio + shift_y;
            graphics_shader_ref(draw->shader, &draw->shader_inputs);
        }
        if (draw->composite_mode != 0U) {
            draw->aux_offset += (uint32_t)aux_start;
            if (draw->clip_head != 0U) {
                draw->clip_head += (uint32_t)aux_start;
            }
            draw->composite_rect[0] = draw->composite_rect[0] * ratio + shift_x;
            draw->composite_rect[1] = draw->composite_rect[1] * ratio + shift_y;
        }
        draw->clip[0] = fmaxf(active_clip[0], draw->clip[0] * ratio + shift_x);
        draw->clip[1] = fmaxf(active_clip[1], draw->clip[1] * ratio + shift_y);
        draw->clip[2] = fminf(active_clip[2], draw->clip[2] * ratio + shift_x);
        draw->clip[3] = fminf(active_clip[3], draw->clip[3] * ratio + shift_y);
        if (draw->geometry != NULL) {
            ++draw->geometry->frame_references;
        }
        if (draw->texture != NULL) {
            ++draw->texture->frame_references;
        }
        if (draw->texture2 != NULL) {
            ++draw->texture2->frame_references;
        }
        if (draw->use_material) {
            draw->aux_offset += (uint32_t)aux_start;
            for (size_t map = 0U; map < SULFUR_GRAPHICS_MATERIAL_REFERENCE_COUNT; ++map) {
                if (draw->material_maps[map].texture != NULL) {
                    ++draw->material_maps[map].texture->frame_references;
                }
            }
        }
    }
    target->primitive_count += cache->primitive_count;
    target->edge_count += cache->edge_count;
    target->aux_count += cache->aux_count;
    target->draw_count += cache->draw_count;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_command_list_capture(sulfur_graphics_target *target,
    sulfur_graphics_command_list **list)
{
    if (target == NULL || list == NULL || !target->frame_active) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *list = NULL;
    sulfur_graphics_command_list *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = graphics_snapshot_capture_range(target,
        0U, target->primitive_count,
        0U, target->edge_count,
        0U, target->aux_count,
        0U, target->draw_count,
        0, 0, target->width, target->height,
        true, true, &created->cache);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        return status;
    }
    *list = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_command_list_replay(sulfur_graphics_target *target,
    const sulfur_graphics_command_list *list)
{
    if (target == NULL || list == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!target->frame_active || target->width == 0U || target->height == 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    return sulfur_graphics_pane_cache_replay(target, &list->cache);
}

void sulfur_graphics_command_list_destroy(sulfur_graphics_command_list *list)
{
    if (list == NULL) {
        return;
    }
    sulfur_graphics_pane_cache_destroy(&list->cache);
}

sulfur_status sulfur_graphics_submit_commands(sulfur_graphics_target *target,
    const sulfur_graphics_command *commands, size_t command_count)
{
    if (target == NULL || (command_count != 0U && commands == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!target->frame_active) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    for (size_t i = 0U; i < command_count; ++i) {
        const sulfur_graphics_command *command = &commands[i];
        sulfur_status status = SULFUR_STATUS_INVALID_ARGUMENT;
        switch (command->kind) {
        case SULFUR_GRAPHICS_COMMAND_CLEAR:
            status = sulfur_graphics_clear(target, command->as.clear);
            break;
        case SULFUR_GRAPHICS_COMMAND_PUSH_STATE:
            status = sulfur_graphics_push_state(target);
            break;
        case SULFUR_GRAPHICS_COMMAND_POP_STATE:
            status = sulfur_graphics_pop_state(target);
            break;
        case SULFUR_GRAPHICS_COMMAND_SET_MAPPING:
            status = sulfur_graphics_set_mapping(target, command->as.transform);
            break;
        case SULFUR_GRAPHICS_COMMAND_APPLY_TRANSFORM:
            status = sulfur_graphics_apply_transform(target, command->as.transform);
            break;
        case SULFUR_GRAPHICS_COMMAND_SET_ORTHOGRAPHIC:
            status = sulfur_graphics_set_orthographic(target,
                command->as.orthographic.left, command->as.orthographic.right,
                command->as.orthographic.top, command->as.orthographic.bottom);
            break;
        case SULFUR_GRAPHICS_COMMAND_SET_CLIP:
            status = sulfur_graphics_set_clip(target,
                command->as.clip.x, command->as.clip.y,
                command->as.clip.width, command->as.clip.height);
            break;
        case SULFUR_GRAPHICS_COMMAND_SET_CLIP_MAPPED:
            status = sulfur_graphics_set_clip_mapped(target,
                command->as.clip.x, command->as.clip.y,
                command->as.clip.width, command->as.clip.height);
            break;
        case SULFUR_GRAPHICS_COMMAND_FILL_RECT:
            status = sulfur_graphics_fill_rect(target,
                command->as.rect.x, command->as.rect.y,
                command->as.rect.width, command->as.rect.height,
                command->as.rect.color);
            break;
        case SULFUR_GRAPHICS_COMMAND_FILL_ROUNDED_RECT:
            status = sulfur_graphics_fill_rounded_rect(target,
                command->as.rect.x, command->as.rect.y,
                command->as.rect.width, command->as.rect.height,
                command->as.rect.radius, command->as.rect.color);
            break;
        case SULFUR_GRAPHICS_COMMAND_FILL_ELLIPSE:
            status = sulfur_graphics_fill_ellipse(target,
                command->as.rect.x, command->as.rect.y,
                command->as.rect.width, command->as.rect.height,
                command->as.rect.color);
            break;
        case SULFUR_GRAPHICS_COMMAND_STROKE_LINE:
            status = sulfur_graphics_stroke_line(target,
                command->as.line.x1, command->as.line.y1,
                command->as.line.x2, command->as.line.y2,
                command->as.line.thickness, command->as.line.color);
            break;
        case SULFUR_GRAPHICS_COMMAND_STROKE_RECT:
            status = sulfur_graphics_stroke_rect(target,
                command->as.stroke_rect.x, command->as.stroke_rect.y,
                command->as.stroke_rect.width, command->as.stroke_rect.height,
                command->as.stroke_rect.thickness, command->as.stroke_rect.color);
            break;
        case SULFUR_GRAPHICS_COMMAND_DRAW:
            status = sulfur_graphics_draw(target,
                command->as.draw.geometry, command->as.draw.color);
            break;
        case SULFUR_GRAPHICS_COMMAND_DRAW_TEXTURED:
            status = sulfur_graphics_draw_textured(target,
                command->as.draw_textured.geometry, command->as.draw_textured.texture,
                command->as.draw_textured.region, command->as.draw_textured.filter,
                command->as.draw_textured.color);
            break;
        case SULFUR_GRAPHICS_COMMAND_DRAW_SPATIAL:
            status = sulfur_graphics_draw_spatial(target,
                command->as.draw_spatial.geometry, command->as.draw_spatial.color,
                command->as.draw_spatial.model, command->as.draw_spatial.view,
                command->as.draw_spatial.projection, command->as.draw_spatial.depth);
            break;
        case SULFUR_GRAPHICS_COMMAND_DRAW_SPATIAL_NORMALS:
            status = sulfur_graphics_draw_spatial_normals(target,
                command->as.draw_spatial_normals.geometry,
                command->as.draw_spatial_normals.model,
                command->as.draw_spatial_normals.view,
                command->as.draw_spatial_normals.projection,
                command->as.draw_spatial_normals.depth);
            break;
        case SULFUR_GRAPHICS_COMMAND_DRAW_SPATIAL_TEXTURED:
            status = sulfur_graphics_draw_spatial_textured(target,
                command->as.draw_spatial_textured.geometry,
                command->as.draw_spatial_textured.texture,
                command->as.draw_spatial_textured.region,
                command->as.draw_spatial_textured.filter,
                command->as.draw_spatial_textured.color,
                command->as.draw_spatial_textured.model,
                command->as.draw_spatial_textured.view,
                command->as.draw_spatial_textured.projection,
                command->as.draw_spatial_textured.depth);
            break;
        case SULFUR_GRAPHICS_COMMAND_DRAW_SPATIAL_MATERIAL:
            status = sulfur_graphics_draw_spatial_material_lights(target,
                command->as.draw_spatial_material.geometry,
                command->as.draw_spatial_material.material,
                command->as.draw_spatial_material.lights,
                command->as.draw_spatial_material.light_count,
                command->as.draw_spatial_material.model,
                command->as.draw_spatial_material.view,
                command->as.draw_spatial_material.projection,
                command->as.draw_spatial_material.depth);
            break;
        case SULFUR_GRAPHICS_COMMAND_DRAW_SPATIAL_LIT:
            status = sulfur_graphics_draw_spatial_lit(target,
                command->as.draw_spatial_lit.geometry,
                command->as.draw_spatial_lit.material,
                command->as.draw_spatial_lit.lighting,
                command->as.draw_spatial_lit.model,
                command->as.draw_spatial_lit.view,
                command->as.draw_spatial_lit.projection,
                command->as.draw_spatial_lit.depth);
            break;
        case SULFUR_GRAPHICS_COMMAND_DRAW_SHADER:
            status = sulfur_graphics_draw_shader(target,
                command->as.draw_shader.geometry,
                command->as.draw_shader.material);
            break;
        case SULFUR_GRAPHICS_COMMAND_DRAW_SPATIAL_SHADER:
            status = sulfur_graphics_draw_spatial_shader(target,
                command->as.draw_spatial_shader.geometry,
                command->as.draw_spatial_shader.material,
                command->as.draw_spatial_shader.model,
                command->as.draw_spatial_shader.view,
                command->as.draw_spatial_shader.projection,
                command->as.draw_spatial_shader.depth);
            break;
        case SULFUR_GRAPHICS_COMMAND_DRAW_TEXT:
            status = sulfur_graphics_draw_text(target,
                command->as.draw_text.text,
                command->as.draw_text.x, command->as.draw_text.baseline,
                command->as.draw_text.size, command->as.draw_text.max_width,
                command->as.draw_text.color);
            break;
        case SULFUR_GRAPHICS_COMMAND_DRAW_COMMAND_LIST:
            status = sulfur_graphics_command_list_replay(target, command->as.command_list);
            break;
        default:
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_pane_begin(sulfur_graphics_target *target,
                                         const void *pane, int32_t x, int32_t y,
                                         uint32_t width, uint32_t height,
                                         int32_t stacking_order, size_t pane_index,
                                         bool visible)
{
    if (target == NULL || !target->frame_active || pane == NULL ||
        target->pane_segment_count == SIZE_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (target->active_pane != NULL || target->state_count != 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_status status = graphics_reserve((void **)&target->pane_segments,
        &target->pane_segment_capacity, target->pane_segment_count + 1U,
        sizeof(*target->pane_segments));
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    size_t sequence = target->pane_segment_count;
    target->active_pane = pane;
    target->pane_origin[0] = (float)x;
    target->pane_origin[1] = (float)y;
    target->pane_size[0] = (float)width;
    target->pane_size[1] = (float)height;
    double frame_width = (double)target->width * target->scale;
    double frame_height = (double)target->height * target->scale;
    target->pane_clip[0] = (float)fmax(0.0, fmin(frame_width, (double)x * target->scale));
    target->pane_clip[1] = (float)fmax(0.0, fmin(frame_height, (double)y * target->scale));
    target->pane_clip[2] = (float)fmax(0.0, fmin(frame_width,
        ((double)x + width) * target->scale));
    target->pane_clip[3] = (float)fmax(0.0, fmin(frame_height,
        ((double)y + height) * target->scale));
    target->pane_clip[2] = fmaxf(target->pane_clip[2], target->pane_clip[0]);
    target->pane_clip[3] = fmaxf(target->pane_clip[3], target->pane_clip[1]);
    uint32_t left = (uint32_t)fmin((double)target->width * target->scale,
                                  fmax(0.0, (double)x * target->scale));
    uint32_t top = (uint32_t)fmin((double)target->height * target->scale,
                                 fmax(0.0, (double)y * target->scale));
    uint32_t right = (uint32_t)fmin((double)target->width * target->scale,
                                   fmax(0.0, ((double)x + width) * target->scale));
    uint32_t bottom = (uint32_t)fmin((double)target->height * target->scale,
                                    fmax(0.0, ((double)y + height) * target->scale));
    target->pane_segments[target->pane_segment_count++] =
        (struct sulfur_graphics_pane_segment){
            .x = x,
            .y = y,
            .width = width,
            .height = height,
            .primitive_start = target->primitive_count,
            .edge_start = target->edge_count,
            .aux_start = target->aux_count,
            .draw_start = target->draw_count,
            .pane_index = pane_index,
            .sequence = sequence,
            .stacking_order = stacking_order,
            .visible = visible,
            .scissor = {
                .offset = {(int32_t)left, (int32_t)top},
                .extent = {right > left ? right - left : 0U,
                           bottom > top ? bottom - top : 0U},
            },
        };
    memcpy(target->clip, target->pane_clip, sizeof(target->clip));
    target->mapping = sulfur_mat4f_identity();
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_pane_end(sulfur_graphics_target *target,
                                       const void *pane)
{
    if (target == NULL || !target->frame_active || target->active_pane != pane ||
        pane == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (target->state_count != 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    struct sulfur_graphics_pane_segment *segment =
        &target->pane_segments[target->pane_segment_count - 1U];
    segment->primitive_end = target->primitive_count;
    segment->edge_end = target->edge_count;
    segment->aux_end = target->aux_count;
    segment->draw_end = target->draw_count;
    target->clip_path_head = 0U;
    target->clip_path_depth = 0U;
    target->active_pane = NULL;
    target->pane_origin[0] = 0.0f;
    target->pane_origin[1] = 0.0f;
    target->pane_size[0] = (float)target->width;
    target->pane_size[1] = (float)target->height;
    target->clip[0] = 0.0f;
    target->clip[1] = 0.0f;
    target->clip[2] = (float)target->width * target->scale;
    target->clip[3] = (float)target->height * target->scale;
    target->mapping = sulfur_mat4f_identity();
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_graphics_set_modulation(sulfur_graphics_target *target, float red, float green, float blue,
    float alpha)
{
    if (target == NULL) {
        return;
    }
    target->modulate[0] = red;
    target->modulate[1] = green;
    target->modulate[2] = blue;
    target->modulate[3] = alpha;
    target->modulate_enabled = true;
}

void sulfur_graphics_get_modulation(const sulfur_graphics_target *target, float modulate[4])
{
    if (target == NULL || modulate == NULL) {
        return;
    }
    if (!target->modulate_enabled) {
        modulate[0] = 1.0f;
        modulate[1] = 1.0f;
        modulate[2] = 1.0f;
        modulate[3] = 1.0f;
        return;
    }
    memcpy(modulate, target->modulate, sizeof(target->modulate));
}

static void graphics_modulate_primitive(const sulfur_graphics_target *target,
    struct sulfur_graphics_primitive *primitive)
{
    if (!target->modulate_enabled) {
        return;
    }
    primitive->color[0] *= target->modulate[0];
    primitive->color[1] *= target->modulate[1];
    primitive->color[2] *= target->modulate[2];
    primitive->color[3] *= target->modulate[3];
}

sulfur_status sulfur_graphics_add_primitive(sulfur_graphics_target *target,
                                            struct sulfur_graphics_primitive primitive)
{
    if (target == NULL || target->primitive_count == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    graphics_modulate_primitive(target, &primitive);
    sulfur_status status = graphics_reserve((void **)&target->primitives,
                                            &target->primitive_capacity,
                                            target->primitive_count + 1U,
                                            sizeof(*target->primitives));
    if (status == SULFUR_STATUS_SUCCESS) {
        target->primitives[target->primitive_count++] = primitive;
    }
    return status;
}

sulfur_status sulfur_graphics_add_edge(sulfur_graphics_target *target,
                                       struct sulfur_graphics_edge edge)
{
    if (target == NULL || target->edge_count >= 16777216U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_status status = graphics_reserve((void **)&target->edges,
                                            &target->edge_capacity,
                                            target->edge_count + 1U,
                                            sizeof(*target->edges));
    if (status == SULFUR_STATUS_SUCCESS) {
        target->edges[target->edge_count++] = edge;
    }
    return status;
}

sulfur_status sulfur_graphics_draw(sulfur_graphics_target *target,
                                   sulfur_graphics_geometry *geometry,
                                   sulfur_graphics_color color)
{
    if (target == NULL || !target->frame_active || geometry == NULL ||
        geometry->context != target->context || geometry->frame_references == UINT32_MAX ||
        target->draw_count == SIZE_MAX ||
        !isfinite(color.red) || !isfinite(color.green) ||
        !isfinite(color.blue) || !isfinite(color.alpha) ||
        color.red < 0.0f || color.red > 1.0f ||
        color.green < 0.0f || color.green > 1.0f ||
        color.blue < 0.0f || color.blue > 1.0f ||
        color.alpha < 0.0f || color.alpha > 1.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (target->width == 0U || target->height == 0U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_mat4f window_from_geometry = sulfur_transform_compose_f32(
        sulfur_transform_translation_f32((sulfur_vec3f){
            target->pane_origin[0], target->pane_origin[1], 0.0f}), target->mapping);
    sulfur_mat4f clip_from_window = (sulfur_mat4f){{
        2.0f / target->width, 0.0f, 0.0f, -1.0f,
        0.0f, 2.0f / target->height, 0.0f, -1.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    }};
    sulfur_mat4f transform = sulfur_transform_compose_f32(clip_from_window,
                                                           window_from_geometry);
    for (size_t i = 0U; i < 16U; ++i) {
        if (!isfinite(transform.m[i])) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    sulfur_status status = graphics_reserve((void **)&target->draws,
        &target->draw_capacity, target->draw_count + 1U, sizeof(*target->draws));
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    struct sulfur_graphics_draw *draw = &target->draws[target->draw_count++];
    if (target->modulate_enabled) {
        color.red *= target->modulate[0];
        color.green *= target->modulate[1];
        color.blue *= target->modulate[2];
        color.alpha *= target->modulate[3];
    }
    *draw = (struct sulfur_graphics_draw){
        .geometry = geometry,
        .topology = geometry->topology,
        .index_count = geometry->index_count,
        .color = color,
        .primitive_end = (uint32_t)target->primitive_count,
        .transform = transform,
    };
    memcpy(draw->clip, target->clip, sizeof(draw->clip));
    ++geometry->frame_references;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_draw_native(sulfur_graphics_target *target,
                                          sulfur_graphics_record_function record,
                                          void *user)
{
    if (target == NULL || !target->frame_active || record == NULL ||
        target->draw_count == SIZE_MAX || target->primitive_count > UINT32_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (target->width == 0U || target->height == 0U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_status status = graphics_reserve((void **)&target->draws,
        &target->draw_capacity, target->draw_count + 1U, sizeof(*target->draws));
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    struct sulfur_graphics_draw *draw = &target->draws[target->draw_count++];
    *draw = (struct sulfur_graphics_draw){
        .native_record = record,
        .native_user = user,
        .primitive_end = (uint32_t)target->primitive_count,
    };
    memcpy(draw->clip, target->clip, sizeof(draw->clip));
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status graphics_spatial_transform(sulfur_graphics_target *target,
                                                sulfur_mat4f model, sulfur_mat4f view,
                                                sulfur_mat4f projection,
                                                sulfur_graphics_depth_state depth,
                                                sulfur_mat4f *transform,
                                                uint32_t *pipeline_state)
{
    if (target == NULL || !target->frame_active ||
        target->width == 0U || target->height == 0U ||
        depth.cull < SULFUR_GRAPHICS_CULL_NONE ||
        depth.cull > SULFUR_GRAPHICS_CULL_BACK ||
        (depth.write && !depth.test)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0U; i < 16U; ++i) {
        if (!isfinite(model.m[i]) || !isfinite(view.m[i]) ||
            !isfinite(projection.m[i])) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    sulfur_mat4f pane_from_clip = {{
        target->pane_size[0] / target->width, 0.0f, 0.0f,
        (2.0f * target->pane_origin[0] + target->pane_size[0]) / target->width - 1.0f,
        0.0f, target->pane_size[1] / target->height, 0.0f,
        (2.0f * target->pane_origin[1] + target->pane_size[1]) / target->height - 1.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    }};
    *transform = sulfur_transform_compose_f32(pane_from_clip,
        sulfur_transform_compose_f32(projection,
            sulfur_transform_compose_f32(view, model)));
    if (depth.write) {
        target->post_projection = sulfur_transform_compose_f32(pane_from_clip, projection);
        target->post_projection_valid = true;
    }
    for (size_t i = 0U; i < 16U; ++i) {
        if (!isfinite(transform->m[i])) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    *pipeline_state = (depth.test ? 1U : 0U) |
                      (depth.write ? 2U : 0U) |
                      ((uint32_t)depth.cull << 2U) |
                      (depth.clockwise_front ? 16U : 0U);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_draw_spatial(sulfur_graphics_target *target,
                                           sulfur_graphics_geometry *geometry,
                                           sulfur_graphics_color color,
                                           sulfur_mat4f model, sulfur_mat4f view,
                                           sulfur_mat4f projection,
                                           sulfur_graphics_depth_state depth)
{
    sulfur_mat4f transform;
    uint32_t pipeline_state;
    sulfur_status status = graphics_spatial_transform(target, model, view,
        projection, depth, &transform, &pipeline_state);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_graphics_draw(target, geometry, color);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    struct sulfur_graphics_draw *draw = &target->draws[target->draw_count - 1U];
    draw->transform = transform;
    draw->pipeline_state = pipeline_state;
    return SULFUR_STATUS_SUCCESS;
}

static bool graphics_shader_inputs_valid(const sulfur_graphics_shader *shader,
    const sulfur_graphics_shader_inputs *inputs)
{
    for (size_t i = 0U; i < 4U; ++i) {
        if (!isfinite(inputs->parameters[i])) {
            return false;
        }
    }
    for (uint32_t i = 0U; i < shader->texture_count; ++i) {
        const sulfur_graphics_material_map map = inputs->textures[i];
        if (map.texture == NULL || map.texture->context != shader->context || map.texture->shadow ||
            map.texture->view_type != VK_IMAGE_VIEW_TYPE_2D ||
            map.texture->release_pending || map.texture->frame_references > UINT32_MAX - SULFUR_GRAPHICS_SHADER_TEXTURES ||
            map.filter < SULFUR_GRAPHICS_FILTER_NEAREST || map.filter > SULFUR_GRAPHICS_FILTER_LINEAR) {
            return false;
        }
    }
    return true;
}

static void graphics_shader_ref(sulfur_graphics_shader *shader, const sulfur_graphics_shader_inputs *inputs)
{
    ++shader->references;
    for (uint32_t i = 0U; i < shader->texture_count; ++i) {
        ++inputs->textures[i].texture->frame_references;
    }
}

static void graphics_shader_unref(sulfur_graphics_shader *shader, const sulfur_graphics_shader_inputs *inputs)
{
    --shader->references;
    for (uint32_t i = 0U; i < shader->texture_count; ++i) {
        graphics_release_texture_reference(inputs->textures[i].texture);
    }
}

sulfur_status graphics_shader_retain_material(sulfur_graphics_context *context,
    const sulfur_graphics_shader_material *material)
{
    if (material == NULL || material->shader == NULL || material->shader->context != context ||
        material->shader->kind != SULFUR_GRAPHICS_SHADER_GEOMETRY ||
        material->shader->references == SIZE_MAX ||
        !graphics_shader_inputs_valid(material->shader, &material->inputs) ||
        !(material->color.red >= 0.0f && material->color.red <= 1.0f &&
          material->color.green >= 0.0f && material->color.green <= 1.0f &&
          material->color.blue >= 0.0f && material->color.blue <= 1.0f &&
          material->color.alpha >= 0.0f && material->color.alpha <= 1.0f)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    ++material->shader->references;
    return SULFUR_STATUS_SUCCESS;
}

void graphics_shader_release_material(const sulfur_graphics_shader_material *material)
{
    if (material->shader != NULL) {
        --material->shader->references;
    }
}

static sulfur_status graphics_validate_shader_draw(const sulfur_graphics_target *target,
    const sulfur_graphics_shader *shader, const sulfur_graphics_shader_inputs *inputs, sulfur_graphics_shader_kind kind)
{
    if (target == NULL || !target->frame_active || target->shadow_atlas || shader == NULL ||
        shader->context != target->context || shader->kind != kind || shader->references == SIZE_MAX ||
        !graphics_shader_inputs_valid(shader, inputs)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t i = 0U; i < shader->texture_count; ++i) {
        const sulfur_graphics_target *owner = inputs->textures[i].texture->owner_target;
        if (owner != NULL && owner->frame_active) {
            return SULFUR_STATUS_RESOURCE_BUSY;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static void graphics_set_shader_draw(sulfur_graphics_target *target, struct sulfur_graphics_draw *draw,
    sulfur_graphics_shader *shader, const sulfur_graphics_shader_inputs *inputs)
{
    draw->shader = shader;
    draw->shader_inputs = *inputs;
    draw->composite_rect[0] = target->pane_origin[0] * target->scale;
    draw->composite_rect[1] = target->pane_origin[1] * target->scale;
    draw->composite_rect[2] = target->pane_size[0] * target->scale;
    draw->composite_rect[3] = target->pane_size[1] * target->scale;
    graphics_shader_ref(shader, inputs);
}

sulfur_status sulfur_graphics_draw_shader(sulfur_graphics_target *target, sulfur_graphics_geometry *geometry,
    const sulfur_graphics_shader_material *material)
{
    if (material == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = graphics_validate_shader_draw(target, material->shader, &material->inputs,
        SULFUR_GRAPHICS_SHADER_GEOMETRY);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw(target, geometry, material->color);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        graphics_set_shader_draw(target, &target->draws[target->draw_count - 1U], material->shader, &material->inputs);
    }
    return status;
}

sulfur_status sulfur_graphics_draw_spatial_shader(sulfur_graphics_target *target, sulfur_graphics_geometry *geometry,
    const sulfur_graphics_shader_material *material, sulfur_mat4f model, sulfur_mat4f view,
    sulfur_mat4f projection, sulfur_graphics_depth_state depth)
{
    if (material == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = graphics_validate_shader_draw(target, material->shader, &material->inputs,
        SULFUR_GRAPHICS_SHADER_GEOMETRY);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_spatial(target, geometry, material->color, model, view, projection, depth);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        graphics_set_shader_draw(target, &target->draws[target->draw_count - 1U], material->shader, &material->inputs);
    }
    return status;
}

sulfur_status graphics_draw_shader_range(sulfur_graphics_target *target, sulfur_graphics_geometry *geometry,
    const sulfur_graphics_shader_material *material, sulfur_mat4f model, sulfur_mat4f view,
    sulfur_mat4f projection, sulfur_graphics_depth_state depth, sulfur_graphics_topology topology,
    uint32_t first_index, uint32_t index_count)
{
    if (geometry == NULL || geometry->indices == NULL || first_index > geometry->index_count ||
        index_count > geometry->index_count - first_index ||
        topology < SULFUR_GRAPHICS_TRIANGLES || topology > SULFUR_GRAPHICS_POINTS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_graphics_draw_spatial_shader(target, geometry, material, model, view, projection, depth);
    if (status == SULFUR_STATUS_SUCCESS) {
        struct sulfur_graphics_draw *draw = &target->draws[target->draw_count - 1U];
        draw->topology = topology;
        draw->first_index = first_index;
        draw->index_count = index_count;
    }
    return status;
}

sulfur_status sulfur_graphics_draw_post_process(sulfur_graphics_target *target, sulfur_graphics_shader *shader,
    const sulfur_graphics_shader_inputs *inputs)
{
    const sulfur_graphics_shader_inputs empty = {0};
    if (inputs == NULL) {
        inputs = &empty;
    }
    sulfur_status status = graphics_validate_shader_draw(target, shader, inputs, SULFUR_GRAPHICS_SHADER_POST_PROCESS);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (target->width == 0U || target->height == 0U || target->draw_count == SIZE_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_mat4f identity = sulfur_mat4f_identity(), transform;
    uint32_t pipeline_state;
    status = graphics_spatial_transform(target, identity, identity, identity,
        (sulfur_graphics_depth_state){0}, &transform, &pipeline_state);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = graphics_reserve((void **)&target->draws, &target->draw_capacity, target->draw_count + 1U,
        sizeof(*target->draws));
    if (status == SULFUR_STATUS_SUCCESS) {
        struct sulfur_graphics_draw *draw = &target->draws[target->draw_count++];
        *draw = (struct sulfur_graphics_draw){.topology = SULFUR_GRAPHICS_TRIANGLES,
            .primitive_end = (uint32_t)target->primitive_count, .transform = transform, .pipeline_state = pipeline_state,
            .color = {1.f, 1.f, 1.f, 1.f}};
        memcpy(draw->clip, target->clip, sizeof(draw->clip));
        graphics_set_shader_draw(target, draw, shader, inputs);
    }
    return status;
}

static sulfur_status graphics_normal_matrix(sulfur_mat4f model, sulfur_mat3f *matrix, float *scale)
{
    sulfur_status status = sulfur_transform_normal_matrix_f32(model, matrix);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    float maximum = 0.0f;
    for (size_t i = 0U; i < 9U; ++i) {
        maximum = fmaxf(maximum, fabsf(matrix->m[i]));
    }
    for (size_t i = 0U; i < 9U; ++i) {
        matrix->m[i] /= maximum;
    }
    if (scale != NULL) {
        *scale = maximum;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_draw_spatial_normals(sulfur_graphics_target *target,
    sulfur_graphics_geometry *geometry, sulfur_mat4f model, sulfur_mat4f view,
    sulfur_mat4f projection, sulfur_graphics_depth_state depth)
{
    if (geometry == NULL || !geometry->has_normals) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_mat3f matrix;
    sulfur_status status = graphics_normal_matrix(model, &matrix, NULL);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_spatial(target, geometry, (sulfur_graphics_color){1, 1, 1, 1},
                                               model, view, projection, depth);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    struct sulfur_graphics_draw *draw = &target->draws[target->draw_count - 1U];
    draw->normal_matrix = matrix;
    draw->visualize_normals = true;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_draw_textured(sulfur_graphics_target *target,
                                            sulfur_graphics_geometry *geometry,
                                            sulfur_graphics_texture *texture,
                                            const sulfur_graphics_image_region *region,
                                            sulfur_graphics_filter filter,
                                            sulfur_graphics_color color)
{
    if (target == NULL || geometry == NULL || texture == NULL || texture->shadow ||
        texture->view_type != VK_IMAGE_VIEW_TYPE_2D ||
        geometry->context != target->context || texture->context != target->context ||
        !geometry->has_texcoords || !texture->initialized ||
        texture->owner_target == target ||
        texture->frame_references == UINT32_MAX ||
        (filter != SULFUR_GRAPHICS_FILTER_NEAREST &&
         filter != SULFUR_GRAPHICS_FILTER_LINEAR)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (texture->owner_target != NULL && texture->owner_target->frame_active) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_graphics_image_region selected = region != NULL ? *region :
        (sulfur_graphics_image_region){0U, 0U, texture->width, texture->height};
    if (selected.width == 0U || selected.height == 0U ||
        selected.x >= texture->width || selected.y >= texture->height ||
        selected.width > texture->width - selected.x ||
        selected.height > texture->height - selected.y) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_graphics_draw(target, geometry, color);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    struct sulfur_graphics_draw *draw = &target->draws[target->draw_count - 1U];
    draw->texture = texture;
    draw->region = selected;
    draw->filter = filter;
    ++texture->frame_references;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_draw_image(sulfur_graphics_target *target, const sulfur_image *image,
    float x, float y, float width, float height)
{
    if (target == NULL || !target->frame_active || image == NULL || !isfinite(x) || !isfinite(y) ||
        !isfinite(width) || !isfinite(height) || width <= 0.f || height <= 0.f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const float positions[] = {x, y, x + width, y, x + width, y + height, x, y + height};
    const float texcoords[] = {0.f, 0.f, 1.f, 0.f, 1.f, 1.f, 0.f, 1.f};
    const uint32_t indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
    const sulfur_graphics_geometry_description desc = {
        .positions = positions, .position_components = 2U, .vertex_count = 4U, .texcoords = texcoords,
        .indices = indices, .index_count = 6U, .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    sulfur_graphics_geometry *geometry = NULL;
    sulfur_graphics_texture *texture = NULL;
    sulfur_status status = sulfur_graphics_geometry_create(target->context, &desc, &geometry);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_create_from_image(target->context, image, &texture);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, geometry, texture, NULL, SULFUR_GRAPHICS_FILTER_LINEAR,
            (sulfur_graphics_color){1.f, 1.f, 1.f, 1.f});
    }
    sulfur_graphics_texture_release(texture);
    sulfur_graphics_geometry_release(geometry);
    return status;
}

sulfur_status sulfur_graphics_draw_spatial_textured(
    sulfur_graphics_target *target, sulfur_graphics_geometry *geometry,
    sulfur_graphics_texture *texture, const sulfur_graphics_image_region *region,
    sulfur_graphics_filter filter, sulfur_graphics_color color,
    sulfur_mat4f model, sulfur_mat4f view, sulfur_mat4f projection,
    sulfur_graphics_depth_state depth)
{
    sulfur_mat4f transform;
    uint32_t pipeline_state;
    sulfur_status status = graphics_spatial_transform(target, model, view,
        projection, depth, &transform, &pipeline_state);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_graphics_draw_textured(target, geometry, texture, region,
        filter, color);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    struct sulfur_graphics_draw *draw = &target->draws[target->draw_count - 1U];
    draw->transform = transform;
    draw->pipeline_state = pipeline_state;
    return SULFUR_STATUS_SUCCESS;
}

struct sulfur_graphics_recording_info sulfur_graphics_target_recording(const sulfur_graphics_target *target)
{
    return target != NULL ? (struct sulfur_graphics_recording_info){
        target->context, target->width, target->height, target->scale,
        target->pane_origin[0], target->pane_origin[1], target->frame_active,
    } : (struct sulfur_graphics_recording_info){0};
}

sulfur_graphics_context *sulfur_graphics_texture_update_context(const sulfur_graphics_texture *texture)
{
    return texture != NULL && texture->owner_target == NULL ? texture->context : NULL;
}

sulfur_graphics_context *sulfur_graphics_sprite_context(const sulfur_graphics_sprite_geometry *sprite)
{
    return sprite != NULL ? sprite->context : NULL;
}

sulfur_status sulfur_graphics_push_state(sulfur_graphics_target *target)
{
    if (target == NULL || !target->frame_active) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (target->state_count == 256U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const sulfur_status status = graphics_reserve((void **)&target->states, &target->state_capacity,
        target->state_count + 1U, sizeof(*target->states));
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    struct sulfur_graphics_state *state = &target->states[target->state_count++];
    *state = (struct sulfur_graphics_state){
        .mapping = target->mapping, .clip_path_head = target->clip_path_head,
        .clip_path_depth = target->clip_path_depth, .primitive_count = target->primitive_count,
        .edge_count = target->edge_count, .aux_count = target->aux_count, .draw_count = target->draw_count,
        .deferred_textures = target->deferred_textures,
    };
    memcpy(state->clip, target->clip, sizeof(state->clip));
    memcpy(state->clip_path_stack, target->clip_path_stack, sizeof(state->clip_path_stack));
    memcpy(state->modulate, target->modulate, sizeof(state->modulate));
    state->modulate_enabled = target->modulate_enabled;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status graphics_pop_state(sulfur_graphics_target *target, bool discard)
{
    if (target == NULL || !target->frame_active || target->state_count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const struct sulfur_graphics_state *state = &target->states[--target->state_count];
    if (discard) {
        sulfur_graphics_release_draws_from(target, state->draw_count);
        target->primitive_count = state->primitive_count;
        target->edge_count = state->edge_count;
        target->aux_count = state->aux_count;
        sulfur_graphics_target_reclaim_deferred(target, state->deferred_textures);
    }
    target->mapping = state->mapping;
    memcpy(target->clip, state->clip, sizeof(target->clip));
    target->clip_path_head = state->clip_path_head;
    target->clip_path_depth = state->clip_path_depth;
    memcpy(target->clip_path_stack, state->clip_path_stack, sizeof(target->clip_path_stack));
    memcpy(target->modulate, state->modulate, sizeof(target->modulate));
    target->modulate_enabled = state->modulate_enabled;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_pop_state(sulfur_graphics_target *target)
{
    return graphics_pop_state(target, false);
}

sulfur_status sulfur_graphics_discard_state(sulfur_graphics_target *target)
{
    return graphics_pop_state(target, true);
}

void sulfur_graphics_reset_path_clip(sulfur_graphics_target *target)
{
    target->clip_path_head = 0U;
    target->clip_path_depth = 0U;
}

uint32_t sulfur_graphics_current_path_clip(const sulfur_graphics_target *target)
{
    return target->clip_path_head;
}

sulfur_status sulfur_graphics_set_mapping(sulfur_graphics_target *target,
                                          sulfur_mat4f geometry_to_pane)
{
    if (target == NULL || !target->frame_active) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0U; i < 16U; ++i) {
        if (!isfinite(geometry_to_pane.m[i])) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    target->mapping = geometry_to_pane;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_get_mapping(const sulfur_graphics_target *target,
                                          sulfur_mat4f *geometry_to_pane)
{
    if (target == NULL || geometry_to_pane == NULL || !target->frame_active) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *geometry_to_pane = target->mapping;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_apply_transform(sulfur_graphics_target *target,
                                              sulfur_mat4f transform)
{
    if (target == NULL || !target->frame_active) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_graphics_set_mapping(target,
        sulfur_transform_compose_f32(target->mapping, transform));
}

sulfur_status sulfur_graphics_set_orthographic(sulfur_graphics_target *target,
                                               float left, float right,
                                               float top, float bottom)
{
    if (target == NULL || !target->frame_active ||
        !isfinite(left) || !isfinite(right) || !isfinite(top) ||
        !isfinite(bottom) || left == right || top == bottom ||
        target->pane_size[0] == 0.0f || target->pane_size[1] == 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    float x_scale = target->pane_size[0] / (right - left);
    float y_scale = target->pane_size[1] / (bottom - top);
    sulfur_mat4f mapping = (sulfur_mat4f){{
        x_scale, 0.0f, 0.0f, -left * x_scale,
        0.0f, y_scale, 0.0f, -top * y_scale,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    }};
    for (size_t i = 0U; i < 16U; ++i) {
        if (!isfinite(mapping.m[i])) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    target->mapping = mapping;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_convert(sulfur_graphics_target *target,
                                      sulfur_graphics_space from,
                                      sulfur_graphics_space to,
                                      sulfur_vec3f point, sulfur_vec3f *result)
{
    if (target == NULL || !target->frame_active || result == NULL ||
        from < SULFUR_GRAPHICS_GEOMETRY_SPACE ||
        from > SULFUR_GRAPHICS_FRAMEBUFFER_SPACE ||
        to < SULFUR_GRAPHICS_GEOMETRY_SPACE ||
        to > SULFUR_GRAPHICS_FRAMEBUFFER_SPACE ||
        !isfinite(point.x) || !isfinite(point.y) || !isfinite(point.z)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (from == to) {
        *result = point;
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_vec3f pane_point = point;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (from == SULFUR_GRAPHICS_GEOMETRY_SPACE) {
        status = sulfur_transform_point_f32(target->mapping, point, &pane_point);
    } else if (from == SULFUR_GRAPHICS_WINDOW_SPACE) {
        pane_point.x -= target->pane_origin[0];
        pane_point.y -= target->pane_origin[1];
    } else if (from == SULFUR_GRAPHICS_FRAMEBUFFER_SPACE) {
        pane_point.x = pane_point.x / target->scale - target->pane_origin[0];
        pane_point.y = pane_point.y / target->scale - target->pane_origin[1];
    }
    if (status != SULFUR_STATUS_SUCCESS ||
        !isfinite(pane_point.x) || !isfinite(pane_point.y) ||
        !isfinite(pane_point.z)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_vec3f converted = pane_point;
    if (to == SULFUR_GRAPHICS_GEOMETRY_SPACE) {
        sulfur_mat4f inverse;
        status = sulfur_transform_inverse_f32(target->mapping, &inverse);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_transform_point_f32(inverse, pane_point, &converted);
        }
    } else if (to == SULFUR_GRAPHICS_WINDOW_SPACE) {
        converted.x += target->pane_origin[0];
        converted.y += target->pane_origin[1];
    } else if (to == SULFUR_GRAPHICS_FRAMEBUFFER_SPACE) {
        converted.x = (converted.x + target->pane_origin[0]) * target->scale;
        converted.y = (converted.y + target->pane_origin[1]) * target->scale;
    }
    if (status != SULFUR_STATUS_SUCCESS ||
        !isfinite(converted.x) || !isfinite(converted.y) ||
        !isfinite(converted.z)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *result = converted;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_begin(sulfur_graphics_target *target,
                                    uint32_t width, uint32_t height, float scale)
{
    if (target == NULL || !isfinite(scale) || scale <= 0.0f ||
        (target->shadow_atlas && target->shadow_update_count == 0U) ||
        (double)width * (double)scale > (double)INT32_MAX ||
        (double)height * (double)scale > (double)INT32_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (target->closing || target->frame_active) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_status shader_status = sulfur_graphics_flush_shader_work(target->context);
    if (shader_status != SULFUR_STATUS_SUCCESS) {
        return shader_status;
    }
    if (target->offscreen && target->offscreen_texture != NULL && target->offscreen_texture->frame_references != 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    target->width = width;
    target->height = height;
    target->scale = scale;
    target->primitive_count = 0U;
    target->edge_count = 0U;
    target->aux_count = 0U;
    target->clip_path_head = 0U;
    target->clip_path_depth = 0U;
    sulfur_graphics_release_draws_from(target, 0U);
    target->pane_segment_count = 0U;
    target->active_pane = NULL;
    target->pane_origin[0] = 0.0f;
    target->pane_origin[1] = 0.0f;
    target->pane_size[0] = (float)width;
    target->pane_size[1] = (float)height;
    target->mapping = sulfur_mat4f_identity();
    target->clip[0] = 0.0f;
    target->clip[1] = 0.0f;
    target->clip[2] = (float)width * scale;
    target->clip[3] = (float)height * scale;
    target->modulate[0] = 1.0f;
    target->modulate[1] = 1.0f;
    target->modulate[2] = 1.0f;
    target->modulate[3] = 1.0f;
    target->modulate_enabled = false;
    target->post_projection_valid = false;
    target->frame_active = true;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_clear(sulfur_graphics_target *target,
                                    sulfur_graphics_color color)
{
    if (target == NULL || !target->frame_active) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (target->active_pane != NULL) {
        float previous_clip[4];
        memcpy(previous_clip, target->clip, sizeof(previous_clip));
        memcpy(target->clip, target->pane_clip, sizeof(target->clip));
        sulfur_status status = sulfur_graphics_fill_rect(target, 0.0f, 0.0f,
            target->pane_size[0], target->pane_size[1], color);
        memcpy(target->clip, previous_clip, sizeof(target->clip));
        return status;
    }
    if (target->state_count != 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    float previous_clip[4];
    memcpy(previous_clip, target->clip, sizeof(previous_clip));
    target->clip[0] = 0.0f;
    target->clip[1] = 0.0f;
    target->clip[2] = (float)target->width * target->scale;
    target->clip[3] = (float)target->height * target->scale;
    sulfur_status status = sulfur_graphics_fill_rect(target, 0.0f, 0.0f,
        (float)target->width, (float)target->height, color);
    memcpy(target->clip, previous_clip, sizeof(previous_clip));
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_release_draws_from(target, 0U);
        target->primitives[0] = target->primitives[target->primitive_count - 1U];
        target->primitives[0].extra[2] = 0.0f;
        target->primitives[0].extra[3] = 0.0f;
        target->primitive_count = 1U;
        target->edge_count = 0U;
        target->aux_count = 0U;
        target->clip_path_head = 0U;
        target->clip_path_depth = 0U;
        target->pane_segment_count = 0U;
    }
    return status;
}

sulfur_status sulfur_graphics_set_clip(sulfur_graphics_target *target,
                                       float x, float y, float width, float height)
{
    if (target == NULL || !target->frame_active || !isfinite(x) || !isfinite(y) ||
        !isfinite(width) || !isfinite(height) ||
        width < 0.0f || height < 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    float scale = (float)target->scale;
    float clip[4] = {
        (x + target->pane_origin[0]) * scale,
        (y + target->pane_origin[1]) * scale,
        (x + width + target->pane_origin[0]) * scale,
        (y + height + target->pane_origin[1]) * scale,
    };
    if (!isfinite(clip[0]) || !isfinite(clip[1]) ||
        !isfinite(clip[2]) || !isfinite(clip[3])) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (target->active_pane != NULL) {
        clip[0] = fmaxf(clip[0], target->pane_clip[0]);
        clip[1] = fmaxf(clip[1], target->pane_clip[1]);
        clip[2] = fminf(clip[2], target->pane_clip[2]);
        clip[3] = fminf(clip[3], target->pane_clip[3]);
        clip[2] = fmaxf(clip[2], clip[0]);
        clip[3] = fmaxf(clip[3], clip[1]);
    }
    memcpy(target->clip, clip, sizeof(clip));
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_get_clip(const sulfur_graphics_target *target,
                                       float *x, float *y, float *width,
                                       float *height)
{
    if (target == NULL || !target->frame_active || x == NULL || y == NULL ||
        width == NULL || height == NULL || !(target->scale > 0.0f)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    float scale = (float)target->scale;
    *x = target->clip[0] / scale - target->pane_origin[0];
    *y = target->clip[1] / scale - target->pane_origin[1];
    *width = (target->clip[2] - target->clip[0]) / scale;
    *height = (target->clip[3] - target->clip[1]) / scale;
    return SULFUR_STATUS_SUCCESS;
}

/* Clip rectangles in geometry coordinates under an axis-aligned mapping, which scales and
   translates each axis independently. */
static bool axis_aligned_mapping(const sulfur_mat4f *mapping)
{
    return mapping->m[1] == 0.0f && mapping->m[4] == 0.0f && mapping->m[0] != 0.0f && mapping->m[5] != 0.0f &&
        isfinite(mapping->m[0]) && isfinite(mapping->m[5]);
}

sulfur_status sulfur_graphics_set_clip_mapped(sulfur_graphics_target *target,
                                              float x, float y, float width, float height)
{
    if (target == NULL || !isfinite(x) || !isfinite(y) || !isfinite(width) || !isfinite(height) ||
        width < 0.0f || height < 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_mat4f *m = &target->mapping;
    if (!axis_aligned_mapping(m)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    float x0 = m->m[0] * x + m->m[3], x1 = m->m[0] * (x + width) + m->m[3];
    float y0 = m->m[5] * y + m->m[7], y1 = m->m[5] * (y + height) + m->m[7];
    return sulfur_graphics_set_clip(target, fminf(x0, x1), fminf(y0, y1), fabsf(x1 - x0), fabsf(y1 - y0));
}

sulfur_status sulfur_graphics_get_clip_mapped(const sulfur_graphics_target *target,
                                              float *x, float *y, float *width, float *height)
{
    if (x == NULL || y == NULL || width == NULL || height == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    float px, py, pw, ph;
    sulfur_status status = sulfur_graphics_get_clip(target, &px, &py, &pw, &ph);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_mat4f *m = &target->mapping;
    if (!axis_aligned_mapping(m)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    float x0 = (px - m->m[3]) / m->m[0], x1 = (px + pw - m->m[3]) / m->m[0];
    float y0 = (py - m->m[7]) / m->m[5], y1 = (py + ph - m->m[7]) / m->m[5];
    *x = fminf(x0, x1);
    *y = fminf(y0, y1);
    *width = fabsf(x1 - x0);
    *height = fabsf(y1 - y0);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status graphics_add_aux(sulfur_graphics_target *target,
                                      struct sulfur_graphics_aux_vec4 value,
                                      uint8_t tag)
{
    if (target == NULL || target->aux_count >= 16777215U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    size_t old_cap = target->aux_capacity;
    sulfur_status status = graphics_reserve((void **)&target->aux,
                                            &target->aux_capacity,
                                            target->aux_count + 1U,
                                            sizeof(*target->aux));
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (target->aux_capacity != old_cap) {
        uint8_t *grown = realloc(target->aux_tags, target->aux_capacity);
        if (grown == NULL) {
            target->aux_capacity = old_cap;
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        target->aux_tags = grown;
    }
    target->aux[target->aux_count] = value;
    target->aux_tags[target->aux_count] = tag;
    ++target->aux_count;
    return SULFUR_STATUS_SUCCESS;
}

static float graphics_srgb_to_linear_ch(float c)
{
    c = c < 0.0f ? 0.0f : (c > 1.0f ? 1.0f : c);
    return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
}

static sulfur_status graphics_emit_gradient(
    sulfur_graphics_target *target, const sulfur_graphics_gradient_description *desc,
    uint32_t *grad_head_out)
{
    if (target == NULL || desc == NULL || grad_head_out == NULL ||
        desc->stops == NULL || desc->stop_count == 0U || desc->stop_count > 256U ||
        (desc->type == SULFUR_GRAPHICS_GRADIENT_BILINEAR &&
            (desc->stop_count != 4U || desc->spread != SULFUR_GRAPHICS_SPREAD_PAD ||
             desc->p0[0] == desc->p1[0] || desc->p0[1] == desc->p1[1])) ||
        !isfinite(desc->p0[0]) || !isfinite(desc->p0[1]) ||
        !isfinite(desc->p1[0]) || !isfinite(desc->p1[1]) ||
        !isfinite(desc->r0) || !isfinite(desc->r1) || !isfinite(desc->opacity) ||
        desc->r0 < 0.0f || desc->r1 < 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0U; i < 9U; ++i) {
        if (!isfinite(desc->gradient_to_geometry.m[i])) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }

    size_t aux_base = target->aux_count;
    sulfur_mat3d geom_to_pane = sulfur_transform_2d_matrix_f64(
        target->mapping.m[0], target->mapping.m[4],
        target->mapping.m[1], target->mapping.m[5],
        target->mapping.m[3], target->mapping.m[7]);
    sulfur_mat3d scale_m = sulfur_transform_2d_scale_f64(
        (double)target->scale, (double)target->scale);
    sulfur_mat3d grad_to_rel = sulfur_mat3d_multiply(
        scale_m, sulfur_mat3d_multiply(geom_to_pane, desc->gradient_to_geometry));
    sulfur_mat3d rel_to_grad = sulfur_mat3d_identity();
    float p0x = desc->p0[0], p0y = desc->p0[1];
    float p1x = desc->p1[0], p1y = desc->p1[1];
    float r0 = desc->r0, r1 = desc->r1;
    uint32_t gtype = (uint32_t)desc->type;
    if (sulfur_mat3d_inverse(grad_to_rel, &rel_to_grad) != SULFUR_STATUS_SUCCESS ||
        (desc->type == SULFUR_GRAPHICS_GRADIENT_RADIAL && r1 <= 0.0f)) {
        gtype = 0U;
        p0x = p0y = p1x = p1y = 0.0f;
        rel_to_grad = sulfur_mat3d_identity();
    }

    float scale = (float)target->scale;
    float opacity = desc->opacity < 0.0f ? 0.0f : (desc->opacity > 1.0f ? 1.0f : desc->opacity);
    sulfur_status st = graphics_add_aux(target, (struct sulfur_graphics_aux_vec4){{
        (float)gtype, (float)desc->stop_count, (float)desc->spread, opacity}},
        SULFUR_AUX_TAG_PLAIN);
    if (st == SULFUR_STATUS_SUCCESS) {
        st = graphics_add_aux(target, (struct sulfur_graphics_aux_vec4){{
            (float)rel_to_grad.m[0], (float)rel_to_grad.m[1],
            (float)rel_to_grad.m[2], desc->linear_interpolation ? 1.0f : 0.0f}},
            SULFUR_AUX_TAG_PLAIN);
    }
    if (st == SULFUR_STATUS_SUCCESS) {
        st = graphics_add_aux(target, (struct sulfur_graphics_aux_vec4){{
            (float)rel_to_grad.m[3], (float)rel_to_grad.m[4],
            (float)rel_to_grad.m[5], 0.0f}},
            SULFUR_AUX_TAG_PLAIN);
    }
    if (st == SULFUR_STATUS_SUCCESS) {
        st = graphics_add_aux(target, (struct sulfur_graphics_aux_vec4){{
            p0x, p0y, p1x, p1y}}, SULFUR_AUX_TAG_PLAIN);
    }
    if (st == SULFUR_STATUS_SUCCESS) {
        st = graphics_add_aux(target, (struct sulfur_graphics_aux_vec4){{
            r0, r1, target->pane_origin[0] * scale, target->pane_origin[1] * scale}},
            SULFUR_AUX_TAG_ORIGIN_ZW);
    }

    float prev_off = 0.0f;
    for (size_t s = 0U; s < desc->stop_count && st == SULFUR_STATUS_SUCCESS; ++s) {
        sulfur_graphics_color c = desc->stops[s].color;
        float off = desc->stops[s].offset;
        if (!isfinite(off) || !isfinite(c.red) || !isfinite(c.green) ||
            !isfinite(c.blue) || !isfinite(c.alpha)) {
            st = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        off = off < 0.0f ? 0.0f : (off > 1.0f ? 1.0f : off);
        if (s > 0U && off < prev_off) {
            off = prev_off;
        }
        prev_off = off;
        float a = c.alpha < 0.0f ? 0.0f : (c.alpha > 1.0f ? 1.0f : c.alpha);
        float r = c.red < 0.0f ? 0.0f : (c.red > 1.0f ? 1.0f : c.red);
        float g = c.green < 0.0f ? 0.0f : (c.green > 1.0f ? 1.0f : c.green);
        float b = c.blue < 0.0f ? 0.0f : (c.blue > 1.0f ? 1.0f : c.blue);
        if (desc->linear_interpolation) {
            r = graphics_srgb_to_linear_ch(r);
            g = graphics_srgb_to_linear_ch(g);
            b = graphics_srgb_to_linear_ch(b);
        }
        st = graphics_add_aux(target, (struct sulfur_graphics_aux_vec4){{
            r * a, g * a, b * a, a}}, SULFUR_AUX_TAG_PLAIN);
        if (st == SULFUR_STATUS_SUCCESS) {
            st = graphics_add_aux(target, (struct sulfur_graphics_aux_vec4){{
                off, 0.0f, 0.0f, 0.0f}}, SULFUR_AUX_TAG_PLAIN);
        }
    }
    if (st != SULFUR_STATUS_SUCCESS) {
        target->aux_count = aux_base;
        return st;
    }
    *grad_head_out = (uint32_t)(aux_base + 1U);
    return SULFUR_STATUS_SUCCESS;
}

static bool graphics_color_valid(sulfur_graphics_color color)
{
    return color.red >= 0 && color.red <= 1 && color.green >= 0 && color.green <= 1 &&
        color.blue >= 0 && color.blue <= 1 && color.alpha >= 0 && color.alpha <= 1;
}

static sulfur_status graphics_fill_path_ex(sulfur_graphics_target *target,
    const sulfur_graphics_path_contour *contours, size_t contour_count,
    sulfur_graphics_fill_rule rule, sulfur_graphics_color color, uint32_t grad_head);

static sulfur_status graphics_shape_ex(sulfur_graphics_target *target, uint32_t kind,
                                       float a, float b, float c, float d, float detail,
                                       sulfur_graphics_color color, uint32_t grad_head)
{
    if (target == NULL || !target->frame_active || !isfinite(a) || !isfinite(b) || !isfinite(c) ||
        !isfinite(d) || !isfinite(detail) || !graphics_color_valid(color)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    /* Axis-aligned mappings scale and translate shapes in place. Rotated mappings
       rebuild the shape as a transformed path so UI animation can rotate controls. */
    const sulfur_mat4f *m = &target->mapping;
    if ((m->m[1] != 0.0f || m->m[4] != 0.0f) && kind != 2U) {
        float points[64];
        uint32_t count = 0U;
        if (kind == 4U) {
            for (uint32_t i = 0U; i < 24U; ++i) {
                float angle = (float)i * 6.28318530718f / 24.0f;
                points[count * 2U] = a + c * 0.5f + cosf(angle) * c * 0.5f;
                points[count * 2U + 1U] = b + d * 0.5f + sinf(angle) * d * 0.5f;
                ++count;
            }
        } else if (kind == 1U && detail > 0.0f) {
            float radius = fminf(detail, fminf(c, d) * 0.5f);
            const float corners[4][2] = {{a + c - radius, b + radius}, {a + c - radius, b + d - radius},
                {a + radius, b + d - radius}, {a + radius, b + radius}};
            const float starts[4] = {-1.57079632679f, 0.0f, 1.57079632679f, 3.14159265359f};
            for (uint32_t corner = 0U; corner < 4U; ++corner) {
                for (uint32_t step = 0U; step <= 4U; ++step) {
                    float angle = starts[corner] + (float)step * 1.57079632679f / 4.0f;
                    points[count * 2U] = corners[corner][0] + cosf(angle) * radius;
                    points[count * 2U + 1U] = corners[corner][1] + sinf(angle) * radius;
                    ++count;
                }
            }
        } else {
            points[0] = a; points[1] = b;
            points[2] = a + c; points[3] = b;
            points[4] = a + c; points[5] = b + d;
            points[6] = a; points[7] = b + d;
            count = 4U;
        }
        sulfur_graphics_path_contour contour = {points, count};
        return graphics_fill_path_ex(target, &contour, 1U, SULFUR_GRAPHICS_FILL_NONZERO, color, grad_head);
    }
    if (kind == 2U && (m->m[1] != 0.0f || m->m[4] != 0.0f)) {
        sulfur_vec3f first = {0}, last = {0};
        sulfur_status mapped = sulfur_transform_point_f32(*m, (sulfur_vec3f){a, b, 0.0f}, &first);
        if (mapped == SULFUR_STATUS_SUCCESS) {
            mapped = sulfur_transform_point_f32(*m, (sulfur_vec3f){c, d, 0.0f}, &last);
        }
        if (mapped != SULFUR_STATUS_SUCCESS) {
            return mapped;
        }
        a = first.x; b = first.y; c = last.x; d = last.y;
        detail *= sqrtf(fabsf(m->m[0] * m->m[5] - m->m[1] * m->m[4]));
    } else if (m->m[1] == 0.0f && m->m[4] == 0.0f && m->m[0] != 0.0f && m->m[5] != 0.0f &&
        (m->m[0] != 1.0f || m->m[5] != 1.0f || m->m[3] != 0.0f || m->m[7] != 0.0f)) {
        if (kind == 2U) {
            a = m->m[0] * a + m->m[3];
            c = m->m[0] * c + m->m[3];
            b = m->m[5] * b + m->m[7];
            d = m->m[5] * d + m->m[7];
            detail *= sqrtf(fabsf(m->m[0] * m->m[5]));
        } else {
            const float x0 = m->m[0] * a + m->m[3], x1 = m->m[0] * (a + c) + m->m[3];
            const float y0 = m->m[5] * b + m->m[7], y1 = m->m[5] * (b + d) + m->m[7];
            a = fminf(x0, x1);
            b = fminf(y0, y1);
            c = fabsf(x1 - x0);
            d = fabsf(y1 - y0);
            detail *= fminf(fabsf(m->m[0]), fabsf(m->m[5]));
        }
    }
    float scale = (float)target->scale;
    struct sulfur_graphics_primitive primitive = {
        .bounds = {(a + target->pane_origin[0]) * scale,
                   (b + target->pane_origin[1]) * scale,
                   (c + (kind == 2U ? target->pane_origin[0] : 0.0f)) * scale,
                   (d + (kind == 2U ? target->pane_origin[1] : 0.0f)) * scale},
        .color = {color.red, color.green, color.blue, color.alpha},
        .detail = {detail * scale},
        .extra = {(float)kind, 0.0f, (float)grad_head, (float)target->clip_path_head},
    };
    for (size_t i = 0U; i < 4U; ++i) {
        if (!isfinite(primitive.bounds[i])) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    if (!isfinite(primitive.detail[0])) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    memcpy(primitive.clip, target->clip, sizeof(primitive.clip));
    return sulfur_graphics_add_primitive(target, primitive);
}

static sulfur_status graphics_shape(sulfur_graphics_target *target, uint32_t kind,
                                    float a, float b, float c, float d, float detail,
                                    sulfur_graphics_color color)
{
    return graphics_shape_ex(target, kind, a, b, c, d, detail, color, 0U);
}

sulfur_status sulfur_graphics_fill_rect(sulfur_graphics_target *target,
                                        float x, float y, float width, float height,
                                        sulfur_graphics_color color)
{
    if (width < 0.0f || height < 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return graphics_shape(target, 0U, x, y, width, height, 0.0f, color);
}

sulfur_status sulfur_graphics_fill_rounded_rect(sulfur_graphics_target *target,
                                                float x, float y, float width, float height,
                                                float radius, sulfur_graphics_color color)
{
    if (width < 0.0f || height < 0.0f || radius < 0.0f ||
        radius > width * 0.5f || radius > height * 0.5f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return graphics_shape(target, 1U, x, y, width, height, radius, color);
}

sulfur_status sulfur_graphics_fill_ellipse(sulfur_graphics_target *target,
                                           float x, float y, float width,
                                           float height, sulfur_graphics_color color)
{
    if (width < 0.0f || height < 0.0f) return SULFUR_STATUS_INVALID_ARGUMENT;
    return graphics_shape(target, 4U, x, y, width, height, 0.0f, color);
}

static sulfur_status graphics_fill_path_ex(
    sulfur_graphics_target *target, const sulfur_graphics_path_contour *contours,
    size_t contour_count, sulfur_graphics_fill_rule rule,
    sulfur_graphics_color color, uint32_t grad_head)
{
    if (target == NULL || !target->frame_active || contours == NULL ||
        contour_count == 0U || contour_count > 100000U ||
        (rule != SULFUR_GRAPHICS_FILL_NONZERO &&
         rule != SULFUR_GRAPHICS_FILL_EVEN_ODD) ||
        !isfinite(color.red) || !isfinite(color.green) ||
        !isfinite(color.blue) || !isfinite(color.alpha) ||
        color.red < 0.0f || color.red > 1.0f ||
        color.green < 0.0f || color.green > 1.0f ||
        color.blue < 0.0f || color.blue > 1.0f ||
        color.alpha < 0.0f || color.alpha > 1.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t start = target->edge_count;
    float min_x = INFINITY, min_y = INFINITY;
    float max_x = -INFINITY, max_y = -INFINITY;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t contour = 0U; contour < contour_count &&
         status == SULFUR_STATUS_SUCCESS; ++contour) {
        const sulfur_graphics_path_contour *path = &contours[contour];
        if (path->points == NULL || path->point_count < 3U ||
            path->point_count > 1000000U) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        for (uint32_t i = 0U; i < path->point_count; ++i) {
            uint32_t next = (i + 1U) % path->point_count;
            sulfur_vec3f first = {path->points[i * 2U],
                path->points[i * 2U + 1U], 0.0f};
            sulfur_vec3f last = {path->points[next * 2U],
                path->points[next * 2U + 1U], 0.0f};
            sulfur_vec3f mapped_first = {0}, mapped_last = {0};
            status = sulfur_transform_point_f32(target->mapping,
                first, &mapped_first);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_transform_point_f32(target->mapping,
                    last, &mapped_last);
            }
            if (status != SULFUR_STATUS_SUCCESS) break;
            float scale = (float)target->scale;
            struct sulfur_graphics_edge edge = {
                .x1 = (mapped_first.x + target->pane_origin[0]) * scale,
                .y1 = (mapped_first.y + target->pane_origin[1]) * scale,
                .x2 = (mapped_last.x + target->pane_origin[0]) * scale,
                .y2 = (mapped_last.y + target->pane_origin[1]) * scale,
            };
            if (!isfinite(edge.x1) || !isfinite(edge.y1) ||
                !isfinite(edge.x2) || !isfinite(edge.y2)) {
                status = SULFUR_STATUS_INVALID_RANGE;
                break;
            }
            min_x = fminf(min_x, fminf(edge.x1, edge.x2));
            min_y = fminf(min_y, fminf(edge.y1, edge.y2));
            max_x = fmaxf(max_x, fmaxf(edge.x1, edge.x2));
            max_y = fmaxf(max_y, fmaxf(edge.y1, edge.y2));
            status = sulfur_graphics_add_edge(target, edge);
            if (status != SULFUR_STATUS_SUCCESS) break;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        struct sulfur_graphics_primitive primitive = {
            .bounds = {min_x, min_y, max_x, max_y},
            .color = {color.red, color.green, color.blue, color.alpha},
            .detail = {(float)start, (float)(target->edge_count - start)},
            .extra = {
                3.0f,
                rule == SULFUR_GRAPHICS_FILL_EVEN_ODD ? 1.0f : 0.0f,
                (float)grad_head,
                (float)target->clip_path_head,
            },
        };
        memcpy(primitive.clip, target->clip, sizeof(primitive.clip));
        status = sulfur_graphics_add_primitive(target, primitive);
    }
    if (status != SULFUR_STATUS_SUCCESS) target->edge_count = start;
    return status;
}

sulfur_status sulfur_graphics_fill_path(sulfur_graphics_target *target,
    const sulfur_graphics_path_contour *contours, size_t contour_count,
    sulfur_graphics_fill_rule rule, sulfur_graphics_color color)
{
    return graphics_fill_path_ex(target, contours, contour_count, rule, color, 0U);
}

sulfur_status sulfur_graphics_stroke_line(sulfur_graphics_target *target,
                                          float x1, float y1, float x2, float y2,
                                          float thickness, sulfur_graphics_color color)
{
    if (thickness <= 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return graphics_shape(target, 2U, x1, y1, x2, y2, thickness, color);
}

sulfur_status sulfur_graphics_stroke_rect(sulfur_graphics_target *target,
                                          float x, float y, float width, float height,
                                          float thickness, sulfur_graphics_color color)
{
    if (width < 0.0f || height < 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_graphics_stroke_line(target, x, y, x + width, y,
                                                       thickness, color);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_stroke_line(target, x + width, y, x + width,
                                             y + height, thickness, color);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_stroke_line(target, x + width, y + height, x,
                                             y + height, thickness, color);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_stroke_line(target, x, y + height, x, y,
                                             thickness, color);
    }
    return status;
}

enum { CHART_INTERVALS = 4 };

struct chart_axis {
    double minimum, maximum;
    float origin, length, label_width;
    char labels[CHART_INTERVALS + 1][32];
};

static float chart_series_size(const sulfur_graphics_chart_series *series)
{
    if (series->size > 0) {
        return series->size;
    }
    if (series->kind == SULFUR_GRAPHICS_CHART_BAR) {
        return 0.75f;
    }
    return series->kind == SULFUR_GRAPHICS_CHART_SCATTER ? 6 : 2;
}

static sulfur_status chart_limits(struct chart_axis *axis, double minimum, double maximum)
{
    if (minimum != 0 || maximum != 0) {
        if (!isfinite(minimum) || !isfinite(maximum) || minimum >= maximum) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (minimum > axis->minimum || maximum < axis->maximum) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        axis->minimum = minimum;
        axis->maximum = maximum;
    } else if (axis->minimum == axis->maximum) {
        const double padding = fmax(1, fabs(axis->minimum) * 0.05);
        axis->minimum -= padding;
        axis->maximum += padding;
    }
    return isfinite(axis->maximum - axis->minimum) ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_RANGE;
}

static float chart_position(const struct chart_axis *axis, double value)
{
    return axis->origin + axis->length * (float)((value - axis->minimum) / (axis->maximum - axis->minimum));
}

static sulfur_status chart_labels(struct chart_axis *axis, sulfur_graphics_font *font, float size)
{
    for (int precision = 5; precision <= 17; ++precision) {
        bool distinct = true;
        for (unsigned i = 0; i <= CHART_INTERVALS; ++i) {
            const double fraction = (double)i / CHART_INTERVALS;
            const double value = i == CHART_INTERVALS ? axis->maximum :
                axis->minimum + (axis->maximum - axis->minimum) * fraction;
            int length = snprintf(axis->labels[i], sizeof(axis->labels[i]), "%.*g", precision, value);
            if (length < 0 || (size_t)length >= sizeof(axis->labels[i])) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            if (i > 0 && strcmp(axis->labels[i - 1], axis->labels[i]) == 0) {
                distinct = false;
                break;
            }
        }
        if (distinct) {
            for (unsigned i = 0; i <= CHART_INTERVALS; ++i) {
                float width;
                sulfur_status status = sulfur_graphics_font_measure(font, axis->labels[i], size, &width);
                if (status != SULFUR_STATUS_SUCCESS) {
                    return status;
                }
                axis->label_width = fmaxf(axis->label_width, width);
            }
            return SULFUR_STATUS_SUCCESS;
        }
    }
    return SULFUR_STATUS_INVALID_RANGE;
}

static sulfur_status chart_grid(sulfur_graphics_target *target, const sulfur_graphics_chart *chart,
    struct chart_axis *horizontal, struct chart_axis *vertical, float radius)
{
    sulfur_graphics_font *font;
    const float size = chart->label_size;
    sulfur_status status = sulfur_graphics_get_default_font(target->context, &font);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = chart_labels(horizontal, font, size);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = chart_labels(vertical, font, size);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const float left = fmaxf(vertical->label_width + size + radius, horizontal->label_width / 2);
    horizontal->origin += left;
    horizontal->length -= left + fmaxf(radius, horizontal->label_width / 2);
    vertical->origin -= size * 1.75f + radius;
    vertical->length += size * 1.75f + radius + fmaxf(size, radius);
    if (horizontal->length < CHART_INTERVALS * (horizontal->label_width + size * 0.5f) ||
        -vertical->length < CHART_INTERVALS * size * 1.5f) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_graphics_color grid = chart->axis_color;
    grid.alpha *= 0.22f;
    const float x = horizontal->origin, y = vertical->origin;
    for (unsigned i = 0; i <= CHART_INTERVALS; ++i) {
        const float fraction = (float)i / CHART_INTERVALS;
        const float tick_x = x + horizontal->length * fraction;
        const float tick_y = y + vertical->length * fraction;
        status = sulfur_graphics_stroke_line(target, tick_x, y, tick_x, y + vertical->length, 1, grid);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_stroke_line(target, x, tick_y, x + horizontal->length, tick_y, 1, grid);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw_font_text(target, font, horizontal->labels[i], tick_x,
                y + radius + size * 1.4f, size, 0, SULFUR_GRAPHICS_TEXT_CENTER, chart->axis_color);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw_font_text(target, font, vertical->labels[i],
                x - radius - size * 0.65f, tick_y + size * 0.35f, size, 0, SULFUR_GRAPHICS_TEXT_RIGHT,
                chart->axis_color);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    if (vertical->minimum <= 0 && vertical->maximum >= 0) {
        const float zero = chart_position(vertical, 0);
        status = sulfur_graphics_stroke_line(target, x, zero, x + horizontal->length, zero, 1, chart->axis_color);
    }
    return status;
}

static sulfur_status chart_draw_series(sulfur_graphics_target *target, const sulfur_graphics_chart_series *series,
    const struct chart_axis *horizontal, const struct chart_axis *vertical)
{
    const float size = chart_series_size(series);
    float previous_x = 0, previous_y = 0;
    for (size_t i = 0; i < series->point_count; ++i) {
        const sulfur_vec2d point = series->points[i];
        const float x = chart_position(horizontal, point.x);
        const float y = chart_position(vertical, point.y);
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        if (series->kind == SULFUR_GRAPHICS_CHART_BAR) {
            const float left = chart_position(horizontal, point.x - size * 0.5);
            const float right = chart_position(horizontal, point.x + size * 0.5);
            const float zero = chart_position(vertical, 0);
            status = sulfur_graphics_fill_rect(target, left, fminf(zero, y), right - left,
                fabsf(y - zero), series->color);
        } else if (series->kind == SULFUR_GRAPHICS_CHART_SCATTER || series->point_count == 1) {
            status = sulfur_graphics_fill_ellipse(target, x - size / 2, y - size / 2, size, size, series->color);
        } else if (i > 0) {
            const bool step = series->kind == SULFUR_GRAPHICS_CHART_STEP;
            status = sulfur_graphics_stroke_line(target, previous_x, previous_y, x, step ? previous_y : y,
                size, series->color);
            if (step && status == SULFUR_STATUS_SUCCESS && previous_y != y) {
                status = sulfur_graphics_stroke_line(target, x, previous_y, x, y, size, series->color);
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        previous_x = x;
        previous_y = y;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_draw_chart(sulfur_graphics_target *target,
    const sulfur_graphics_chart *chart, float x, float y, float width, float height)
{
    if (target == NULL || !target->frame_active || chart == NULL || chart->series == NULL ||
        chart->series_count == 0 || chart->series_count > SIZE_MAX / sizeof(*chart->series) ||
        !isfinite(x) || !isfinite(y) || !isfinite(x + width) || !isfinite(y + height) ||
        width <= 0 || height <= 0 || !isfinite(chart->label_size) || chart->label_size < 0 ||
        !graphics_color_valid(chart->axis_color)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct chart_axis horizontal = {.minimum = INFINITY, .maximum = -INFINITY, .origin = x, .length = width};
    struct chart_axis vertical = {.minimum = INFINITY, .maximum = -INFINITY, .origin = y + height, .length = -height};
    float radius = 0;
    for (size_t i = 0; i < chart->series_count; ++i) {
        const sulfur_graphics_chart_series *series = &chart->series[i];
        if (series->kind < SULFUR_GRAPHICS_CHART_LINE || series->kind > SULFUR_GRAPHICS_CHART_BAR ||
            series->points == NULL || series->point_count == 0 || series->point_count > SIZE_MAX / sizeof(*series->points) ||
            !isfinite(series->size) || series->size < 0 || !graphics_color_valid(series->color)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const bool bars = series->kind == SULFUR_GRAPHICS_CHART_BAR;
        const double half_width = bars ? chart_series_size(series) * 0.5 : 0;
        if (bars) {
            vertical.minimum = fmin(vertical.minimum, 0);
            vertical.maximum = fmax(vertical.maximum, 0);
        } else {
            radius = fmaxf(radius, chart_series_size(series) / 2);
        }
        for (size_t j = 0; j < series->point_count; ++j) {
            const sulfur_vec2d point = series->points[j];
            if (!isfinite(point.x) || !isfinite(point.y)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            if (bars && point.x - half_width == point.x + half_width) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            horizontal.minimum = fmin(horizontal.minimum, point.x - half_width);
            horizontal.maximum = fmax(horizontal.maximum, point.x + half_width);
            vertical.minimum = fmin(vertical.minimum, point.y);
            vertical.maximum = fmax(vertical.maximum, point.y);
        }
    }
    sulfur_status status = chart_limits(&horizontal, chart->x_min, chart->x_max);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = chart_limits(&vertical, chart->y_min, chart->y_max);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (chart->label_size > 0) {
        status = chart_grid(target, chart, &horizontal, &vertical, radius);
    } else {
        if (2 * radius >= fminf(width, height)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        horizontal.origin += radius;
        horizontal.length -= 2 * radius;
        vertical.origin -= radius;
        vertical.length += 2 * radius;
    }
    for (size_t i = 0; i < chart->series_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = chart_draw_series(target, &chart->series[i], &horizontal, &vertical);
    }
    return status;
}

sulfur_status sulfur_graphics_fill_rect_gradient(
    sulfur_graphics_target *target, float x, float y, float width, float height,
    float radius, const sulfur_graphics_gradient_description *gradient)
{
    if (target == NULL || !target->frame_active || width < 0.0f || height < 0.0f ||
        radius < 0.0f || radius > width * 0.5f || radius > height * 0.5f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t aux_save = target->aux_count;
    uint32_t grad_head = 0U;
    sulfur_status st = graphics_emit_gradient(target, gradient, &grad_head);
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }
    st = graphics_shape_ex(target, radius > 0.0f ? 1U : 0U, x, y, width, height,
                           radius, (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f},
                           grad_head);
    if (st != SULFUR_STATUS_SUCCESS) {
        target->aux_count = aux_save;
    }
    return st;
}

sulfur_status sulfur_graphics_fill_ellipse_gradient(
    sulfur_graphics_target *target, float x, float y, float width, float height,
    const sulfur_graphics_gradient_description *gradient)
{
    if (target == NULL || !target->frame_active || width < 0.0f || height < 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t aux_save = target->aux_count;
    uint32_t grad_head = 0U;
    sulfur_status st = graphics_emit_gradient(target, gradient, &grad_head);
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }
    st = graphics_shape_ex(target, 4U, x, y, width, height, 0.0f,
                           (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f}, grad_head);
    if (st != SULFUR_STATUS_SUCCESS) {
        target->aux_count = aux_save;
    }
    return st;
}

sulfur_status sulfur_graphics_fill_path_gradient(
    sulfur_graphics_target *target, const sulfur_graphics_path_contour *contours,
    size_t contour_count, sulfur_graphics_fill_rule rule,
    const sulfur_graphics_gradient_description *gradient)
{
    if (target == NULL || !target->frame_active) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t aux_save = target->aux_count;
    uint32_t grad_head = 0U;
    sulfur_status st = graphics_emit_gradient(target, gradient, &grad_head);
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }
    st = graphics_fill_path_ex(target, contours, contour_count, rule,
                               (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f},
                               grad_head);
    if (st != SULFUR_STATUS_SUCCESS) {
        target->aux_count = aux_save;
    }
    return st;
}

static sulfur_status graphics_stroke_path_internal(
    sulfur_graphics_target *target, const sulfur_contour_f64 *contours,
    size_t contour_count, const sulfur_stroke_style_f64 *stroke_style,
    sulfur_graphics_color color, const sulfur_graphics_gradient_description *gradient)
{
    if (target == NULL || !target->frame_active || contours == NULL ||
        contour_count == 0U || stroke_style == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (stroke_style->width <= 0.0) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_contour_f64 *expanded = NULL;
    size_t expanded_n = 0U;
    sulfur_status st = sulfur_stroke_expand_contours_f64(
        contours, contour_count, stroke_style, &expanded, &expanded_n, 262144U);
    if (st != SULFUR_STATUS_SUCCESS || expanded_n == 0U) {
        sulfur_contours_free_f64(expanded, expanded_n);
        return st;
    }
    sulfur_graphics_path_contour *fcontours =
        calloc(expanded_n, sizeof(*fcontours));
    float **point_bufs = calloc(expanded_n, sizeof(*point_bufs));
    if (fcontours == NULL || point_bufs == NULL) {
        free(fcontours);
        free(point_bufs);
        sulfur_contours_free_f64(expanded, expanded_n);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t valid_n = 0U;
    for (size_t i = 0U; i < expanded_n; ++i) {
        if (expanded[i].count < 3U) {
            continue;
        }
        float *pts = malloc(expanded[i].count * 2U * sizeof(*pts));
        if (pts == NULL) {
            st = SULFUR_STATUS_ALLOCATION_FAILED;
            break;
        }
        for (size_t p = 0U; p < expanded[i].count; ++p) {
            pts[p * 2U] = (float)expanded[i].points[p].x;
            pts[p * 2U + 1U] = (float)expanded[i].points[p].y;
        }
        point_bufs[valid_n] = pts;
        fcontours[valid_n] = (sulfur_graphics_path_contour){
            .points = pts,
            .point_count = (uint32_t)expanded[i].count,
        };
        ++valid_n;
    }
    if (st == SULFUR_STATUS_SUCCESS && valid_n > 0U) {
        if (gradient != NULL) {
            st = sulfur_graphics_fill_path_gradient(
                target, fcontours, valid_n, SULFUR_GRAPHICS_FILL_NONZERO, gradient);
        } else {
            st = sulfur_graphics_fill_path(
                target, fcontours, valid_n, SULFUR_GRAPHICS_FILL_NONZERO, color);
        }
    }
    for (size_t i = 0U; i < valid_n; ++i) {
        free(point_bufs[i]);
    }
    free(point_bufs);
    free(fcontours);
    sulfur_contours_free_f64(expanded, expanded_n);
    return st;
}

sulfur_status sulfur_graphics_stroke_path(
    sulfur_graphics_target *target, const sulfur_contour_f64 *contours,
    size_t contour_count, const sulfur_stroke_style_f64 *stroke_style,
    sulfur_graphics_color color)
{
    return graphics_stroke_path_internal(target, contours, contour_count,
                                         stroke_style, color, NULL);
}

sulfur_status sulfur_graphics_stroke_path_gradient(
    sulfur_graphics_target *target, const sulfur_contour_f64 *contours,
    size_t contour_count, const sulfur_stroke_style_f64 *stroke_style,
    const sulfur_graphics_gradient_description *gradient)
{
    if (gradient == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return graphics_stroke_path_internal(
        target, contours, contour_count, stroke_style,
        (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f}, gradient);
}

sulfur_status sulfur_graphics_push_clip_union_with_shape_clips(
    sulfur_graphics_target *target,
    const sulfur_graphics_path_contour *const *shape_contours,
    const size_t *shape_contour_counts,
    const sulfur_graphics_fill_rule *shape_rules, const uint32_t *shape_clips,
    size_t shape_count)
{
    if (target == NULL || !target->frame_active ||
        (shape_count > 0U &&
         (shape_contours == NULL || shape_contour_counts == NULL || shape_rules == NULL))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (target->clip_path_depth >= 32U || shape_count > 4096U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    size_t edge_save = target->edge_count;
    size_t aux_save = target->aux_count;

    if (shape_count == 0U) {
        sulfur_status st = graphics_add_aux(target, (struct sulfur_graphics_aux_vec4){{
            0.0f, (float)target->clip_path_head, 0.0f, 0.0f}},
            SULFUR_AUX_TAG_CLIP_HDR);
        if (st == SULFUR_STATUS_SUCCESS) {
            st = graphics_add_aux(target, (struct sulfur_graphics_aux_vec4){{
                0.0f, 0.0f, -1.0f, -1.0f}}, SULFUR_AUX_TAG_CLIP_RECT);
        }
        if (st != SULFUR_STATUS_SUCCESS) {
            target->aux_count = aux_save;
            return st;
        }
        target->clip_path_stack[target->clip_path_depth++] = target->clip_path_head;
        target->clip_path_head = (uint32_t)(aux_save + 1U);
        return SULFUR_STATUS_SUCCESS;
    }

    size_t *starts = calloc(shape_count, sizeof(*starts));
    size_t *counts = calloc(shape_count, sizeof(*counts));
    if (starts == NULL || counts == NULL) {
        free(starts);
        free(counts);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }

    float min_x = INFINITY, min_y = INFINITY;
    float max_x = -INFINITY, max_y = -INFINITY;
    float scale = (float)target->scale;
    sulfur_status st = SULFUR_STATUS_SUCCESS;

    for (size_t s = 0U; s < shape_count && st == SULFUR_STATUS_SUCCESS; ++s) {
        starts[s] = target->edge_count;
        const sulfur_graphics_path_contour *contours = shape_contours[s];
        size_t ccount = shape_contour_counts[s];
        if (contours == NULL && ccount > 0U) {
            st = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        for (size_t c = 0U; c < ccount && st == SULFUR_STATUS_SUCCESS; ++c) {
            const sulfur_graphics_path_contour *path = &contours[c];
            if (path->points == NULL || path->point_count < 3U) {
                continue;
            }
            for (uint32_t i = 0U; i < path->point_count; ++i) {
                uint32_t next = (i + 1U) % path->point_count;
                sulfur_vec3f p0 = {path->points[i * 2U], path->points[i * 2U + 1U], 0.0f};
                sulfur_vec3f p1 = {path->points[next * 2U], path->points[next * 2U + 1U], 0.0f};
                sulfur_vec3f mp0 = {0}, mp1 = {0};
                st = sulfur_transform_point_f32(target->mapping, p0, &mp0);
                if (st == SULFUR_STATUS_SUCCESS) {
                    st = sulfur_transform_point_f32(target->mapping, p1, &mp1);
                }
                if (st != SULFUR_STATUS_SUCCESS) {
                    break;
                }
                struct sulfur_graphics_edge edge = {
                    .x1 = (mp0.x + target->pane_origin[0]) * scale,
                    .y1 = (mp0.y + target->pane_origin[1]) * scale,
                    .x2 = (mp1.x + target->pane_origin[0]) * scale,
                    .y2 = (mp1.y + target->pane_origin[1]) * scale,
                };
                min_x = fminf(min_x, fminf(edge.x1, edge.x2));
                min_y = fminf(min_y, fminf(edge.y1, edge.y2));
                max_x = fmaxf(max_x, fmaxf(edge.x1, edge.x2));
                max_y = fmaxf(max_y, fmaxf(edge.y1, edge.y2));
                st = sulfur_graphics_add_edge(target, edge);
                if (st != SULFUR_STATUS_SUCCESS) {
                    break;
                }
            }
        }
        counts[s] = target->edge_count - starts[s];
    }

    if (st == SULFUR_STATUS_SUCCESS) {
        if (!isfinite(min_x)) {
            min_x = min_y = 0.0f;
            max_x = max_y = -1.0f;
        }
        size_t hdr_idx = target->aux_count;
        st = graphics_add_aux(target, (struct sulfur_graphics_aux_vec4){{
            (float)shape_count, (float)target->clip_path_head, 0.0f, 0.0f}},
            SULFUR_AUX_TAG_CLIP_HDR);
        if (st == SULFUR_STATUS_SUCCESS) {
            st = graphics_add_aux(target, (struct sulfur_graphics_aux_vec4){{
                min_x, min_y, max_x, max_y}}, SULFUR_AUX_TAG_CLIP_RECT);
        }
        for (size_t s = 0U; s < shape_count && st == SULFUR_STATUS_SUCCESS; ++s) {
            st = graphics_add_aux(target, (struct sulfur_graphics_aux_vec4){{
                (float)starts[s], (float)counts[s],
                shape_rules[s] == SULFUR_GRAPHICS_FILL_EVEN_ODD ? 1.0f : 0.0f,
                shape_clips != NULL ? (float)shape_clips[s] : 0.0f}}, SULFUR_AUX_TAG_CLIP_SHAPE);
        }
        if (st == SULFUR_STATUS_SUCCESS) {
            target->clip_path_stack[target->clip_path_depth++] = target->clip_path_head;
            target->clip_path_head = (uint32_t)(hdr_idx + 1U);
        }
    }

    free(starts);
    free(counts);
    if (st != SULFUR_STATUS_SUCCESS) {
        target->edge_count = edge_save;
        target->aux_count = aux_save;
    }
    return st;
}

sulfur_status sulfur_graphics_push_clip_union(
    sulfur_graphics_target *target, const sulfur_graphics_path_contour *const *shape_contours,
    const size_t *shape_contour_counts, const sulfur_graphics_fill_rule *shape_rules,
    size_t shape_count)
{
    return sulfur_graphics_push_clip_union_with_shape_clips(
        target, shape_contours, shape_contour_counts, shape_rules, NULL, shape_count);
}

sulfur_status sulfur_graphics_push_clip_path(
    sulfur_graphics_target *target, const sulfur_graphics_path_contour *contours,
    size_t contour_count, sulfur_graphics_fill_rule rule)
{
    if (contours == NULL || contour_count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_graphics_path_contour *const ptrs[1] = {contours};
    const size_t counts[1] = {contour_count};
    const sulfur_graphics_fill_rule rules[1] = {rule};
    return sulfur_graphics_push_clip_union(target, ptrs, counts, rules, 1U);
}

sulfur_status sulfur_graphics_pop_clip_path(sulfur_graphics_target *target)
{
    if (target == NULL || !target->frame_active || target->clip_path_depth == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    target->clip_path_head = target->clip_path_stack[--target->clip_path_depth];
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status graphics_validate_composite_tex(
    const sulfur_graphics_target *target, const sulfur_graphics_texture *tex)
{
    if (tex == NULL || tex->context != target->context || !tex->initialized || tex->view_type != VK_IMAGE_VIEW_TYPE_2D ||
        tex->owner_target == target || tex->frame_references >= UINT32_MAX - 2U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (tex->owner_target != NULL && tex->owner_target->frame_active) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool graphics_unit_interval(float value)
{
    return value >= 0.0f && value <= 1.0f;
}

static bool graphics_material_color(sulfur_vec3f color)
{
    return graphics_unit_interval(color.x) && graphics_unit_interval(color.y) &&
           graphics_unit_interval(color.z);
}

static bool graphics_material_map_valid(sulfur_graphics_material_map map)
{
    return map.texture == NULL || map.filter == SULFUR_GRAPHICS_FILTER_NEAREST ||
           map.filter == SULFUR_GRAPHICS_FILTER_LINEAR;
}

static bool graphics_sampling_valid(sulfur_graphics_map_sampling sampling)
{
    return (unsigned)sampling.wrap_u <= SULFUR_TEXTURE_WRAP_MIRRORED_REPEAT &&
        (unsigned)sampling.wrap_v <= SULFUR_TEXTURE_WRAP_MIRRORED_REPEAT &&
        (!sampling.transform || sulfur_texture_transform_valid(sampling.uv_transform)) &&
        sulfur_texture_sampler_valid(sampling.sampler) &&
        (!sampling.apply_appearance_transform || sulfur_texture_transform_valid(sampling.appearance_transform)) &&
        (!sampling.value_range || (isfinite(sampling.value_base) && isfinite(sampling.value_gain) &&
            fabsf(sampling.value_base) <= 1e6f && fabsf(sampling.value_gain) <= 1e6f));
}

sulfur_status sulfur_graphics_material_init(sulfur_graphics_material *material,
    sulfur_graphics_shading_model shading)
{
    if (material == NULL || (shading != SULFUR_GRAPHICS_SHADING_UNLIT &&
        shading != SULFUR_GRAPHICS_SHADING_TRADITIONAL && shading != SULFUR_GRAPHICS_SHADING_LAMBERT &&
        shading != SULFUR_GRAPHICS_SHADING_PBR)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *material = (sulfur_graphics_material){
        .shading = shading,
        .coverage = SULFUR_GRAPHICS_COVERAGE_OPAQUE,
        .diffuse = {1.f, 1.f, 1.f},
        .opacity = 1.f,
        .alpha_cutoff = .5f,
    };
    if (shading == SULFUR_GRAPHICS_SHADING_TRADITIONAL || shading == SULFUR_GRAPHICS_SHADING_LAMBERT) {
        material->properties.traditional = (sulfur_graphics_traditional_material){
            .ambient_intensity = .2f,
            .shininess = .2f,
            .normal_strength = 1.f,
        };
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_material_validate(const sulfur_graphics_material *material)
{
    if (material == NULL ||
        (material->shading != SULFUR_GRAPHICS_SHADING_UNLIT &&
         material->shading != SULFUR_GRAPHICS_SHADING_TRADITIONAL &&
         material->shading != SULFUR_GRAPHICS_SHADING_LAMBERT &&
         material->shading != SULFUR_GRAPHICS_SHADING_PBR) ||
        material->coverage < SULFUR_GRAPHICS_COVERAGE_OPAQUE ||
        material->coverage > SULFUR_GRAPHICS_COVERAGE_BLENDED ||
        material->color_encoding < SULFUR_COLOR_SRGB || material->color_encoding > SULFUR_COLOR_LINEAR ||
        !graphics_material_color(material->diffuse) ||
        !(material->color_encoding == SULFUR_COLOR_LINEAR ? sulfur_appearance_color_valid(material->emissive) :
            graphics_material_color(material->emissive)) ||
        !graphics_unit_interval(material->opacity) || !isfinite(material->alpha_cutoff) || material->alpha_cutoff < 0.f ||
        !graphics_material_map_valid(material->diffuse_map) ||
        !graphics_material_map_valid(material->emissive_map) ||
        !graphics_material_map_valid(material->opacity_map) ||
        !graphics_sampling_valid(material->diffuse_sampling) ||
        !graphics_sampling_valid(material->emissive_sampling) ||
        !graphics_material_map_valid(material->bump_map) ||
        !graphics_sampling_valid(material->bump_sampling) ||
        !isfinite(material->bump_strength) || fabsf(material->bump_strength) > 1e6f ||
        material->bump_channel < SULFUR_GRAPHICS_OPACITY_LUMINANCE ||
        material->bump_channel > SULFUR_GRAPHICS_OPACITY_ALPHA ||
        !graphics_sampling_valid(material->opacity_sampling) ||
        material->opacity_channel < SULFUR_GRAPHICS_OPACITY_LUMINANCE ||
        material->opacity_channel > SULFUR_GRAPHICS_OPACITY_ALPHA) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (material->shading == SULFUR_GRAPHICS_SHADING_TRADITIONAL || material->shading == SULFUR_GRAPHICS_SHADING_LAMBERT) {
        const sulfur_graphics_traditional_material *traditional = &material->properties.traditional;
        if (!graphics_material_color(traditional->specular) ||
            !graphics_unit_interval(traditional->ambient_intensity) ||
            !graphics_unit_interval(traditional->shininess) ||
            !isfinite(traditional->specular_exponent) || traditional->specular_exponent < 0.f ||
            (traditional->use_ambient_color && !graphics_material_color(traditional->ambient_color)) ||
            !graphics_material_map_valid(traditional->specular_map) ||
            !graphics_material_map_valid(traditional->shininess_map) ||
            !graphics_material_map_valid(traditional->ambient_map) ||
            !graphics_material_map_valid(traditional->normal_map) ||
            !graphics_material_map_valid(traditional->occlusion_map) ||
            !graphics_sampling_valid(traditional->ambient_sampling) ||
            !graphics_sampling_valid(traditional->specular_sampling) ||
            !graphics_sampling_valid(traditional->shininess_sampling) ||
            !graphics_sampling_valid(traditional->normal_sampling) ||
            !graphics_sampling_valid(traditional->occlusion_sampling) ||
            !isfinite(traditional->normal_strength) || traditional->normal_strength < 0.f ||
            traditional->shininess_channel < SULFUR_GRAPHICS_OPACITY_LUMINANCE ||
            traditional->shininess_channel > SULFUR_GRAPHICS_OPACITY_ALPHA) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_lit_material_init(sulfur_graphics_lit_material *material,
    sulfur_graphics_shading_model shading)
{
    if (material == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_graphics_lit_material value = {
        .roughness = 1.f, .specular_reflectance = .04f, .emissive_intensity = 1.f,
        .occlusion = 1.f, .normal_strength = 1.f, .receive_shadows = true,
        .layers = {.clearcoat_normal_strength = 1.f, .optics = sulfur_pbr_optics_default()},
        .metallic_channel = SULFUR_GRAPHICS_OPACITY_RED,
        .roughness_channel = SULFUR_GRAPHICS_OPACITY_RED,
        .occlusion_channel = SULFUR_GRAPHICS_OPACITY_RED,
    };
    sulfur_status status = sulfur_graphics_material_init(&value.surface, shading);
    if (status == SULFUR_STATUS_SUCCESS) {
        *material = value;
    }
    return status;
}

sulfur_status sulfur_graphics_lit_material_validate(const sulfur_graphics_lit_material *material)
{
    if (material == NULL || sulfur_graphics_material_validate(&material->surface) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (material->surface.shading != SULFUR_GRAPHICS_SHADING_PBR) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (!graphics_unit_interval(material->metallic) || !graphics_unit_interval(material->roughness) ||
        !graphics_unit_interval(material->specular_reflectance) || !graphics_unit_interval(material->occlusion) ||
        !isfinite(material->emissive_intensity) || material->emissive_intensity < 0.f ||
        !isfinite(material->normal_strength) ||
        !sulfur_pbr_layers_valid(&material->layers) ||
        !graphics_sampling_valid(material->emissive_sampling)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_graphics_material_map maps[] = {
        material->metallic_map, material->roughness_map, material->occlusion_map, material->normal_map,
    };
    const sulfur_graphics_map_sampling sampling[] = {
        material->metallic_sampling, material->roughness_sampling, material->occlusion_sampling, material->normal_sampling,
    };
    const sulfur_graphics_opacity_channel channels[] = {
        material->metallic_channel, material->roughness_channel, material->occlusion_channel,
    };
    for (size_t i = 0U; i < sizeof(maps) / sizeof(maps[0]); ++i) {
        if (!graphics_material_map_valid(maps[i]) || !graphics_sampling_valid(sampling[i])) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if ((unsigned)material->transmission_channel > SULFUR_TEXTURE_ALPHA ||
        (unsigned)material->thickness_channel > SULFUR_TEXTURE_ALPHA ||
        (unsigned)material->iridescence_channel > SULFUR_TEXTURE_ALPHA ||
        (unsigned)material->iridescence_thickness_channel > SULFUR_TEXTURE_ALPHA) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0U; i < SULFUR_PBR_LAYER_MAP_COUNT; ++i) {
        if (!graphics_material_map_valid(material->layer_maps[i]) ||
            !graphics_sampling_valid(material->layer_sampling[i])) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    for (size_t i = 0U; i < sizeof(channels) / sizeof(channels[0]); ++i) {
        if (channels[i] < SULFUR_GRAPHICS_OPACITY_LUMINANCE || channels[i] > SULFUR_GRAPHICS_OPACITY_ALPHA) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool graphics_output_valid(float exposure_ev, sulfur_graphics_tone_map tone_map)
{
    return isfinite(exposure_ev) && exposure_ev >= -126.f && exposure_ev <= 126.f &&
        tone_map >= SULFUR_GRAPHICS_TONE_MAP_NONE && tone_map <= SULFUR_GRAPHICS_TONE_MAP_ACES;
}

static bool graphics_area_dimension(float size)
{
    return isfinite(size) && size >= 1e-12f && size <= 1e12f;
}

static sulfur_status graphics_area_basis(const sulfur_graphics_light *light, sulfur_vec3d *right, sulfur_vec3d *up)
{
    sulfur_vec3d direction, unit_up;
    if (sulfur_vec3d_normalize((sulfur_vec3d){light->direction.x,light->direction.y,light->direction.z},
            &direction) != SULFUR_STATUS_SUCCESS ||
        sulfur_vec3d_normalize((sulfur_vec3d){light->up.x,light->up.y,light->up.z}, &unit_up) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_vec3d tangent = sulfur_vec3d_cross(unit_up, direction);
    if (sulfur_vec3d_length_sq(tangent) < 1e-10 ||
        sulfur_vec3d_normalize(tangent, right) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *up = sulfur_vec3d_cross(direction, *right);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status graphics_validate_light(const sulfur_graphics_light *light, sulfur_vec3d *direction,
    sulfur_vec3d *up)
{
    if (light == NULL || light->type < SULFUR_GRAPHICS_LIGHT_AMBIENT ||
        light->type > SULFUR_GRAPHICS_LIGHT_AREA || !sulfur_light_color_valid(light->color, light->profile.color_encoding) ||
        !isfinite(light->intensity) || light->intensity < 0.f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_status profile = sulfur_light_profile_validate(light->type, &light->profile);
    if (profile != SULFUR_STATUS_SUCCESS) {
        return profile;
    }
    if (light->type == SULFUR_GRAPHICS_LIGHT_AREA) {
        if (light->shadow_view_count != 0U || light->first_shadow_view != 0U || light->shadow_resolution != 0U ||
            light->shadow_intensity != 0.f) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if (!isfinite(light->position.x) || !isfinite(light->position.y) || !isfinite(light->position.z) ||
            !isfinite(light->range) || light->range < 0.f ||
            light->area_shape < SULFUR_GRAPHICS_AREA_RECTANGLE || light->area_shape > SULFUR_GRAPHICS_AREA_SPHERE ||
            (light->area_samples != 0U && light->area_samples != 4U && light->area_samples != 16U &&
             light->area_samples != 64U && light->area_samples != 256U)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (light->area_shape == SULFUR_GRAPHICS_AREA_RECTANGLE ?
            !graphics_area_dimension(light->width) || !graphics_area_dimension(light->height) :
            !graphics_area_dimension(light->radius)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (light->area_shape != SULFUR_GRAPHICS_AREA_SPHERE) {
            return graphics_area_basis(light, direction, up);
        }
        return SULFUR_STATUS_SUCCESS;
    }
    const bool spot = light->type == SULFUR_GRAPHICS_LIGHT_SPOT;
    if ((light->type == SULFUR_GRAPHICS_LIGHT_DIRECTIONAL || spot) &&
        sulfur_vec3d_normalize((sulfur_vec3d){-light->direction.x, -light->direction.y,
            -light->direction.z}, direction) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if ((light->type == SULFUR_GRAPHICS_LIGHT_POINT || spot) &&
        (!isfinite(light->position.x) || !isfinite(light->position.y) ||
         !isfinite(light->position.z) || !isfinite(light->range) || light->range < 0.f ||
         !isfinite(light->minimum_distance) || light->minimum_distance < 0.f)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (light->has_light_space) {
        if ((!spot && light->type != SULFUR_GRAPHICS_LIGHT_POINT) || !isfinite(light->local_range) ||
            !isfinite(light->local_minimum_distance) || light->local_range < 0.f ||
            light->local_minimum_distance < 0.f) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        sulfur_mat3d wide;
        for (size_t i = 0; i < 9; ++i) {
            if (!isfinite(light->world_to_light.m[i])) return SULFUR_STATUS_INVALID_ARGUMENT;
            wide.m[i] = light->world_to_light.m[i];
        }
        if (sulfur_mat3d_determinant(wide) == 0) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (spot && sulfur_vec3d_normalize(sulfur_mat3d_mul_vec(wide, *direction), direction) != SULFUR_STATUS_SUCCESS) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (spot && (!isfinite(light->inner_cone) || !isfinite(light->outer_cone) ||
                 light->inner_cone < 0.f || light->inner_cone > light->outer_cone ||
                 light->outer_cone > SULFUR_MATH_PI_F32 * .5f)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (light->shadow_view_count != 0U) {
        if (light->type == SULFUR_GRAPHICS_LIGHT_AMBIENT || light->shadow_view_count > 6U ||
            (spot && light->shadow_view_count != 1U) ||
            (light->type == SULFUR_GRAPHICS_LIGHT_POINT && light->shadow_view_count != 6U)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        return sulfur_light_shadow_validate(&(sulfur_light_shadow){.requested = true,
            .intensity = light->shadow_intensity, .depth_bias = light->shadow_depth_bias,
            .normal_bias = light->shadow_normal_bias, .distance = light->shadow_distance,
            .near_plane = light->shadow_near, .far_plane = light->shadow_far,
            .filter_radius = light->shadow_filter_radius, .filter = light->shadow_filter, .update = light->shadow_update});
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_light_validate(const sulfur_graphics_light *light)
{
    sulfur_vec3d direction, up;
    return graphics_validate_light(light, &direction, &up);
}

static sulfur_status graphics_shadow_look(sulfur_vec3f position, sulfur_vec3f direction, sulfur_vec3f up,
    sulfur_mat4f *view)
{
    sulfur_vec3f forward, right;
    sulfur_status status = sulfur_vec3f_normalize(direction, &forward);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (sulfur_vec3f_normalize(up, &up) != SULFUR_STATUS_SUCCESS ||
        fabsf(sulfur_vec3f_dot(forward, up)) > .999f) {
        up = fabsf(forward.y) < .9f ? (sulfur_vec3f){0.f, 1.f, 0.f} : (sulfur_vec3f){0.f, 0.f, 1.f};
    }
    status = sulfur_vec3f_normalize(sulfur_vec3f_cross(forward, up), &right);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_vec3f vertical = sulfur_vec3f_cross(right, forward);
    *view = (sulfur_mat4f){{right.x, right.y, right.z, -sulfur_vec3f_dot(right, position),
        vertical.x, vertical.y, vertical.z, -sulfur_vec3f_dot(vertical, position),
        -forward.x, -forward.y, -forward.z, sulfur_vec3f_dot(forward, position), 0.f, 0.f, 0.f, 1.f}};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status graphics_shadow_directional_view(const sulfur_graphics_light *light,
    const sulfur_vec3f corners[8], const sulfur_mat4f *world_from_camera, float padding,
    sulfur_graphics_shadow_view *view)
{
    sulfur_vec3f center = {0};
    for (size_t i = 0U; i < 8U; ++i) {
        center = sulfur_vec3f_add(center, sulfur_vec3f_scale(corners[i], .125f));
    }
    float radius_squared = 0.f;
    for (size_t i = 0U; i < 8U; ++i) {
        const sulfur_vec3f offset = sulfur_vec3f_sub(corners[i], center);
        radius_squared = fmaxf(radius_squared, sulfur_vec3f_dot(offset, offset));
    }
    const float radius = sqrtf(radius_squared) + padding;
    if (!isfinite(radius) || !(radius > 0.f)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_status status = graphics_shadow_look((sulfur_vec3f){0}, light->direction, light->up, &view->view);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_mat4f from_corners = world_from_camera == NULL ? view->view :
        sulfur_transform_compose_f32(view->view, *world_from_camera);
    sulfur_vec3f aligned_center;
    status = sulfur_transform_point_f32(from_corners, center, &aligned_center);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    float minimum_z = aligned_center.z, maximum_z = aligned_center.z;
    for (size_t i = 0U; i < 8U; ++i) {
        sulfur_vec3f aligned;
        status = sulfur_transform_point_f32(from_corners, corners[i], &aligned);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        minimum_z = fminf(minimum_z, aligned.z);
        maximum_z = fmaxf(maximum_z, aligned.z);
    }
    const float texel_x = view->region.width > 1U ? (2.f * radius) / (float)(view->region.width - 1U) : 0.f;
    const float texel_y = view->region.height > 1U ? (2.f * radius) / (float)(view->region.height - 1U) : 0.f;
    const float half_width = radius + .5f * texel_x, half_height = radius + .5f * texel_y;
    view->view.m[3] = -(texel_x > 0.f ? roundf(aligned_center.x / texel_x) * texel_x : aligned_center.x);
    view->view.m[7] = -(texel_y > 0.f ? roundf(aligned_center.y / texel_y) * texel_y : aligned_center.y);
    const float near = light->shadow_near > 0.f ? light->shadow_near : .05f;
    const float depth_padding = world_from_camera != NULL ? radius + padding : fmaxf(padding, .001f);
    view->view.m[11] = -maximum_z - depth_padding - near;
    const float far = light->shadow_far > 0.f ? light->shadow_far :
        (maximum_z - minimum_z) + 2.f * depth_padding + near;
    return sulfur_transform_orthographic_f32(-half_width, half_width, -half_height, half_height,
        near, far, &view->projection);
}

sulfur_status sulfur_graphics_shadow_views(const sulfur_graphics_light *light,
    const sulfur_graphics_shadow_camera *camera, const sulfur_graphics_shadow_bounds *bounds,
    sulfur_graphics_shadow_view *views, size_t view_count)
{
    if (light != NULL && light->type == SULFUR_GRAPHICS_LIGHT_AREA) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (light == NULL || views == NULL || view_count == 0U || view_count > 6U ||
        view_count != light->shadow_view_count || sulfur_graphics_light_validate(light) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_graphics_shadow_view generated[6] = {0};
    for (size_t i = 0U; i < view_count; ++i) {
        generated[i].region = views[i].region;
        const uint32_t resolution = light->shadow_resolution != 0U ? light->shadow_resolution : 512U;
        if (generated[i].region.width == 0U) {
            generated[i].region.width = resolution;
        }
        if (generated[i].region.height == 0U) {
            generated[i].region.height = resolution;
        }
        generated[i].update = light->shadow_update;
    }
    if (light->type == SULFUR_GRAPHICS_LIGHT_DIRECTIONAL) {
        if ((camera == NULL) == (bounds == NULL) || (bounds != NULL && view_count != 1U)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        sulfur_vec3f corners[8];
        if (bounds != NULL) {
            if (!(bounds->min.x < bounds->max.x) || !(bounds->min.y < bounds->max.y) ||
                !(bounds->min.z < bounds->max.z)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            for (size_t i = 0U; i < 8U; ++i) {
                corners[i] = (sulfur_vec3f){i & 1U ? bounds->max.x : bounds->min.x,
                    i & 2U ? bounds->max.y : bounds->min.y, i & 4U ? bounds->max.z : bounds->min.z};
            }
            sulfur_status status = graphics_shadow_directional_view(light, corners, NULL, 0.f, &generated[0]);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        } else {
            const float near = camera->near_plane;
            const float far = light->shadow_distance > 0.f ? fminf(camera->far_plane, light->shadow_distance) :
                camera->far_plane;
            if (!isfinite(near) || !isfinite(camera->far_plane) || !(near > 0.f && far > near) ||
                !graphics_unit_interval(camera->split_balance) || !graphics_unit_interval(camera->transition_fraction)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            sulfur_mat4f world_from_camera, camera_from_clip;
            if (sulfur_transform_inverse_f32(camera->view, &world_from_camera) != SULFUR_STATUS_SUCCESS ||
                sulfur_transform_inverse_f32(camera->projection, &camera_from_clip) != SULFUR_STATUS_SUCCESS) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            sulfur_vec3f rays[8];
            for (size_t i = 0U; i < 8U; ++i) {
                const sulfur_vec3f clip = {i & 1U ? 1.f : -1.f, i & 2U ? 1.f : -1.f, i & 4U ? 1.f : 0.f};
                if (sulfur_transform_point_f32(camera_from_clip, clip, &rays[i]) != SULFUR_STATUS_SUCCESS) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
            }
            float start = near, overlap = 0.f;
            for (size_t cascade = 0U; cascade < view_count; ++cascade) {
                const double fraction = (double)(cascade + 1U) / (double)view_count;
                const double linear = near + ((double)far - near) * fraction;
                const double logarithmic = near * pow((double)far / near, fraction);
                const float end = camera->cascade_splits != NULL ? camera->cascade_splits[cascade] :
                    cascade + 1U == view_count ? far :
                    (float)(linear + (logarithmic - linear) * camera->split_balance);
                const float padding = camera->cascade_padding == NULL ? 0.f : camera->cascade_padding[cascade];
                if (!isfinite(end) || end <= start || end > far || !isfinite(padding) || padding < 0.f) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                for (size_t i = 0U; i < 8U; ++i) {
                    const sulfur_vec3f ray_start = rays[i % 4U];
                    const sulfur_vec3f ray = sulfur_vec3f_sub(rays[i % 4U + 4U], ray_start);
                    if (!(ray.z < 0.f)) {
                        return SULFUR_STATUS_INVALID_ARGUMENT;
                    }
                    const float depth = i < 4U ? start - overlap : end;
                    corners[i] = sulfur_vec3f_add(ray_start, sulfur_vec3f_scale(ray, (-depth - ray_start.z) / ray.z));
                }
                generated[cascade].split_near = start;
                generated[cascade].split_far = end;
                overlap = (end - start) * camera->transition_fraction;
                generated[cascade].transition = cascade + 1U < view_count ? overlap : 0.f;
                sulfur_status status = graphics_shadow_directional_view(light, corners, &world_from_camera,
                    padding, &generated[cascade]);
                if (status != SULFUR_STATUS_SUCCESS) {
                    return status;
                }
                start = end;
            }
        }
    } else {
        const bool point = light->type == SULFUR_GRAPHICS_LIGHT_POINT;
        const bool local = !point && light->has_light_space;
        const float range = local ? light->local_range : light->range;
        float far = light->shadow_far > 0.f ? light->shadow_far : range;
        if (range > 0.f && far > 0.f) {
            far = fminf(far, range);
        }
        if (light->shadow_distance > 0.f) {
            far = far > 0.f ? fminf(far, light->shadow_distance) : light->shadow_distance;
        }
        const float near = light->shadow_near > 0.f ? light->shadow_near :
            light->range_limited && far > 0.f ? fminf(.05f, far * .01f) : .05f;
        const sulfur_vec3f directions[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0},
            {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        for (size_t i = 0U; i < view_count; ++i) {
            const sulfur_vec3f up = point ? (i == 2U || i == 3U ? (sulfur_vec3f){0, 0, 1} :
                (sulfur_vec3f){0, 1, 0}) : light->up;
            sulfur_status status;
            if (local) {
                const sulfur_mat3f inverse = light->world_to_light;
                const sulfur_vec3f direction = sulfur_mat3f_mul_vec(inverse, light->direction);
                status = graphics_shadow_look((sulfur_vec3f){0}, direction, sulfur_mat3f_mul_vec(inverse, up),
                    &generated[i].view);
                if (status == SULFUR_STATUS_SUCCESS) {
                    const float *m = inverse.m;
                    const sulfur_vec3f offset = sulfur_mat3f_mul_vec(inverse, sulfur_vec3f_scale(light->position, -1.f));
                    const sulfur_mat4f world_to_local = {{m[0],m[1],m[2],offset.x,m[3],m[4],m[5],offset.y,
                        m[6],m[7],m[8],offset.z,0,0,0,1}};
                    generated[i].view = sulfur_mat4f_multiply(generated[i].view, world_to_local);
                    if (sulfur_mat3f_determinant(inverse) < 0.f) {
                        for (size_t j = 0; j < 4; ++j) generated[i].view.m[j] = -generated[i].view.m[j];
                    }
                }
            } else {
                status = graphics_shadow_look(light->position, point ? directions[i] : light->direction,
                    up, &generated[i].view);
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            if (point) {
                generated[i].caster_origin = light->position;
                generated[i].caster_distance = far;
            }
            const float angle = point ? .5f * SULFUR_MATH_PI_F32 :
                fminf(.99999f * SULFUR_MATH_PI_F32, 2.f * light->outer_cone);
            status = sulfur_transform_perspective_f32(angle, 1.f, near, far, &generated[i].projection);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    memcpy(views, generated, view_count * sizeof(*views));
    return SULFUR_STATUS_SUCCESS;
}

static uint32_t graphics_material_map_binding(uint32_t map)
{
    if (map >= SULFUR_GRAPHICS_BASE_MATERIAL_MAP_COUNT) {
        const uint32_t layer = map - SULFUR_GRAPHICS_BASE_MATERIAL_MAP_COUNT;
        if (layer == SULFUR_PBR_DIFFUSE_TRANSMISSION) {
            return 28U;
        }
        if (layer == SULFUR_PBR_DIFFUSE_TRANSMISSION_COLOR) {
            return 29U;
        }
    }
    return map + 1U + (map >= SULFUR_GRAPHICS_BASE_MATERIAL_MAP_COUNT);
}

static bool graphics_material_binding_used(enum graphics_material_layout layout, uint32_t map)
{
    if (map < SULFUR_GRAPHICS_BASE_MATERIAL_MAP_COUNT) {
        return layout != GRAPHICS_MATERIAL_OPTICAL_MINIMAL || (map != 3U && map != 4U && map != 7U);
    }
    if (map < SULFUR_GRAPHICS_BASE_MATERIAL_MAP_COUNT + SULFUR_PBR_TRANSMISSION) {
        return layout == GRAPHICS_MATERIAL_LAYERS || layout == GRAPHICS_MATERIAL_FULL;
    }
    return layout == GRAPHICS_MATERIAL_OPTICAL || layout == GRAPHICS_MATERIAL_OPTICAL_MINIMAL ||
        layout == GRAPHICS_MATERIAL_FULL;
}

static sulfur_status graphics_draw_material_range(sulfur_graphics_target *target,
    sulfur_graphics_geometry *geometry, const sulfur_graphics_material *material,
    const sulfur_graphics_lit_material *pbr, float exposure_ev, sulfur_graphics_tone_map tone_map,
    const sulfur_graphics_lighting *shadows, sulfur_graphics_environment *environment,
    const sulfur_graphics_environment_settings *environment_settings, const sulfur_mat4f *background_rays,
    const sulfur_graphics_fog *fog, const sulfur_graphics_light *lights, size_t light_count, sulfur_mat4f model,
    sulfur_mat4f view, sulfur_mat4f projection, sulfur_graphics_depth_state depth,
    sulfur_graphics_topology topology, uint32_t first_index, uint32_t index_count)
{
    if (target == NULL || !target->frame_active || geometry == NULL ||
        geometry->context != target->context || first_index > geometry->index_count ||
        index_count > geometry->index_count - first_index ||
        topology < SULFUR_GRAPHICS_TRIANGLES || topology > SULFUR_GRAPHICS_POINTS ||
        light_count > 64U || (light_count != 0U && lights == NULL) ||
        sulfur_graphics_material_validate(material) != SULFUR_STATUS_SUCCESS ||
        (material->shading == SULFUR_GRAPHICS_SHADING_PBR && pbr == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const bool lit = material->shading != SULFUR_GRAPHICS_SHADING_UNLIT;
    const bool transmission = pbr != NULL && graphics_material_transmits(pbr);
    sulfur_graphics_environment_settings default_environment;
    sulfur_graphics_environment *reflection = lit ? material->reflection_environment : NULL;
    if (!lit) environment = NULL;
    if ((background_rays == NULL && environment != NULL && environment->background_only) ||
        (reflection != NULL && reflection->background_only)) return SULFUR_STATUS_INVALID_ARGUMENT;
    struct sulfur_graphics_aux_vec4 sky[6];
    bool sky_only = false;
    if (transmission && environment == NULL && reflection == NULL) {
        size_t first = 0U;
        if (target->pane_segment_count != 0U) {
            const struct sulfur_graphics_pane_segment *segment = &target->pane_segments[target->pane_segment_count - 1U];
            first = target->active_pane != NULL ? segment->draw_start : segment->draw_end;
        }
        for (size_t i = target->draw_count; i > first; --i) {
            const struct sulfur_graphics_draw *draw = &target->draws[i - 1U];
            if (draw->environment_background) {
                const size_t base = draw->aux_offset;
                const struct sulfur_graphics_aux_vec4 *entries = target->aux + base + (size_t)target->aux[base + 12U].v[3];
                memcpy(sky, entries, 5U * sizeof(*sky));
                sky[0].v[3] = sky[1].v[3] = 0.f;
                sky[4].v[1] = -1.f;
                sky[4].v[2] = 1.f;
                sky[5] = entries[8];
                environment = draw->environment;
                sky_only = true;
                break;
            }
        }
    }
    if (reflection != NULL && (reflection->lifetime.context != target->context ||
        reflection->lifetime.frame_references >= UINT32_MAX-1U)) return SULFUR_STATUS_INVALID_ARGUMENT;
    const bool reflection_only = environment == NULL && reflection != NULL;
    if (reflection_only) environment = reflection;
    if (environment != NULL && (environment->lifetime.context != target->context ||
        environment->lifetime.frame_references >= UINT32_MAX-1U ||
        !sulfur_graphics_environment_settings_valid(environment_settings))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (environment != NULL && (environment_settings == NULL || reflection_only)) {
        default_environment = sulfur_graphics_environment_default_settings();
        if (reflection_only) default_environment.diffuse_intensity = 0.f;
        environment_settings = &default_environment;
    }
    /* 15 base values, plus 5 PBR map transforms and 11 layer vectors. draw.frag header_size must match. */
    const size_t material_header = pbr != NULL ? 31U : 15U;
    const size_t camera_offset = material_header + 9U * light_count;
    const size_t settings_offset = shadows != NULL ? camera_offset + 1U + 6U * shadows->shadow_view_count : 0U;
    const size_t environment_offset = environment != NULL ?
        (shadows != NULL ? settings_offset + 2U * light_count : camera_offset) : 0U;
    const bool orthographic = projection.m[12] == 0.f && projection.m[13] == 0.f &&
        projection.m[14] == 0.f && projection.m[15] != 0.f;
    sulfur_graphics_traditional_material traditional = {0};
    sulfur_vec3f camera = {0};
    sulfur_mat3f normal = {0};
    float normal_scale = 1.f;
    if (lit) {
        if (!geometry->has_normals ||
            view.m[12] != 0.f || view.m[13] != 0.f || view.m[14] != 0.f || view.m[15] != 1.f) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        sulfur_status status = graphics_normal_matrix(model, &normal, &normal_scale);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        sulfur_mat4f inverse;
        status = sulfur_mat4f_inverse(view, &inverse);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        camera = orthographic ? (sulfur_vec3f){inverse.m[2], inverse.m[6], inverse.m[10]}
                              : (sulfur_vec3f){inverse.m[3], inverse.m[7], inverse.m[11]};
        if (!isfinite(camera.x) || !isfinite(camera.y) || !isfinite(camera.z)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        if (pbr == NULL) {
            traditional = material->properties.traditional;
            if (material->shading == SULFUR_GRAPHICS_SHADING_LAMBERT) {
                traditional.specular = (sulfur_vec3f){0};
                traditional.specular_map = (sulfur_graphics_material_map){0};
                traditional.shininess_map = (sulfur_graphics_material_map){0};
            }
        }
    }
    sulfur_graphics_material_map maps[SULFUR_GRAPHICS_MATERIAL_REFERENCE_COUNT] = {
        material->diffuse_map, material->emissive_map, traditional.specular_map,
        traditional.shininess_map, material->opacity_map, traditional.ambient_map,
        lit ? material->bump_map : (sulfur_graphics_material_map){0}, traditional.occlusion_map, traditional.normal_map,
    };
    sulfur_graphics_map_sampling sampling[SULFUR_GRAPHICS_MATERIAL_SAMPLING_COUNT] = {
        material->diffuse_sampling, material->emissive_sampling, traditional.specular_sampling,
        traditional.shininess_sampling, material->opacity_sampling, traditional.ambient_sampling,
        material->bump_sampling, traditional.occlusion_sampling, traditional.normal_sampling,
    };
    bool layer_maps = false, optical_maps = false;
    enum graphics_material_layout material_layout = GRAPHICS_MATERIAL_BASE;
    const uint32_t bump_slot = pbr != NULL ? 3U : 6U;
    uint32_t requires_data = (1U<<7U) | (1U<<8U) | (1U<<bump_slot);
    if (pbr != NULL) {
        maps[3] = material->bump_map;
        maps[5] = pbr->metallic_map;
        maps[6] = pbr->roughness_map;
        maps[7] = pbr->occlusion_map;
        maps[8] = pbr->normal_map;
        sampling[3] = material->bump_sampling;
        sampling[1] = pbr->emissive_sampling;
        sampling[5] = pbr->metallic_sampling;
        sampling[6] = pbr->roughness_sampling;
        sampling[7] = pbr->occlusion_sampling;
        sampling[8] = pbr->normal_sampling;
        requires_data |= (1U<<5U) | (1U<<6U) | (1U<<7U);
        for (uint32_t i = 0U; i < SULFUR_PBR_LAYER_MAP_COUNT; ++i) {
            const uint32_t slot = SULFUR_GRAPHICS_BASE_MATERIAL_SAMPLING_COUNT + i;
            maps[SULFUR_GRAPHICS_BASE_MATERIAL_MAP_COUNT + i] = pbr->layer_maps[i];
            sampling[slot] = pbr->layer_sampling[i];
            if (i < SULFUR_PBR_TRANSMISSION) {
                layer_maps |= pbr->layer_maps[i].texture != NULL;
            } else {
                optical_maps |= pbr->layer_maps[i].texture != NULL;
            }
            if (sulfur_pbr_layer_map_uses_data(i)) requires_data |= 1U << slot;
        }
        if (layer_maps) {
            material_layout = optical_maps ? GRAPHICS_MATERIAL_FULL : GRAPHICS_MATERIAL_LAYERS;
        } else if (optical_maps) {
            material_layout = GRAPHICS_MATERIAL_OPTICAL;
            if (environment != NULL && maps[3].texture == NULL && maps[4].texture == NULL && maps[7].texture == NULL) {
                material_layout = GRAPHICS_MATERIAL_OPTICAL_MINIMAL;
            }
        }
        const uint32_t varyings[] = {51U, 67U, 59U, 59U, 75U, 63U};
        uint32_t sampler_count = environment != NULL ? 5U : 1U;
        for (uint32_t i = 0U; i < SULFUR_GRAPHICS_MATERIAL_MAP_COUNT; ++i) {
            sampler_count += graphics_material_binding_used(material_layout, i);
        }
        if (sampler_count > target->context->material_sample_limit ||
            varyings[material_layout] > target->context->material_varying_limit) {
            const uint32_t packed_samplers = SULFUR_GRAPHICS_BASE_MATERIAL_MAP_COUNT + (environment != NULL ? 5U : 1U);
            if ((!optical_maps && !layer_maps) || packed_samplers > target->context->material_sample_limit ||
                varyings[GRAPHICS_MATERIAL_PACKED] > target->context->material_varying_limit) {
                return SULFUR_STATUS_UNSUPPORTED;
            }
            material_layout = GRAPHICS_MATERIAL_PACKED;
        }
    }
    const uint32_t optional_data = (pbr == NULL ? 1U<<3U : 0U) |
        (material->opacity_channel != SULFUR_GRAPHICS_OPACITY_ALPHA ? 1U<<4U : 0U);
    bool extra_sampling = optical_maps || layer_maps || maps[bump_slot].texture != NULL ||
        (pbr == NULL && (maps[5].texture != NULL || maps[7].texture != NULL || maps[8].texture != NULL ||
            (maps[3].texture != NULL && traditional.shininess_channel_set)));
    uint32_t presence = 0U, premultiplied = 0U, data_maps = 0U, flip_v = 0U;
    uint32_t uv_offsets[SULFUR_GRAPHICS_MATERIAL_SAMPLING_COUNT] = {0};
    VkSampler material_samplers[SULFUR_GRAPHICS_MATERIAL_SAMPLING_COUNT] = {0};
    const size_t sampling_count = SULFUR_GRAPHICS_BASE_MATERIAL_SAMPLING_COUNT +
        (optical_maps || material_layout == GRAPHICS_MATERIAL_PACKED ? SULFUR_PBR_LAYER_MAP_COUNT :
            layer_maps ? SULFUR_PBR_TRANSMISSION : 0U);
    for (size_t i = 0U; i < sampling_count; ++i) {
        const size_t index = i < SULFUR_GRAPHICS_BASE_MATERIAL_SAMPLING_COUNT ? i :
            i + SULFUR_GRAPHICS_BASE_MATERIAL_MAP_COUNT - SULFUR_GRAPHICS_BASE_MATERIAL_SAMPLING_COUNT;
        sulfur_graphics_texture *texture = maps[index].texture;
        if (texture == NULL) {
            continue;
        }
        sulfur_status status = graphics_validate_composite_tex(target, texture);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (texture->shadow ||
            texture->frame_references > UINT32_MAX - SULFUR_GRAPHICS_MATERIAL_MAP_COUNT) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        presence |= 1U << i;
        const sulfur_graphics_map_sampling map = sampling[i];
        status = graphics_material_uv_offset(geometry, map.texcoord_set, &uv_offsets[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = graphics_material_sampler(target->context, map, maps[index], &material_samplers[i]);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (i < SULFUR_GRAPHICS_BASE_MATERIAL_SAMPLING_COUNT && map.flip_v) {
            flip_v |= 1U << i;
        }
        const uint32_t bit = 1U << i;
        if ((requires_data & bit) != 0U && !texture->supports_data_view) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if (((requires_data | optional_data) & bit) != 0U && texture->supports_data_view) {
            if (map.sampler.mipmapped && texture->mip_levels > 1U && !texture->authored_levels &&
                texture->upload_format == VK_FORMAT_R8G8B8A8_SRGB &&
                (texture->numeric_mips == NULL || texture->numeric_mips->mip_levels <= 1U)) {
                return SULFUR_STATUS_UNSUPPORTED;
            }
            data_maps |= bit;
        }
        extra_sampling |= uv_offsets[i] != 0U || map.apply_appearance_transform || map.value_range || map.nearest_u || map.nearest_v ||
            (map.transform && (map.rotation != 0.f || map.center.x != 0.f || map.center.y != 0.f)) ||
            (pbr == NULL && (i == 1U || i == 2U || i == 3U) && (map.transform || map.flip_v));
        if (texture->premultiplied) {
            premultiplied |= 1U << i;
        }
    }
    if (shadows != NULL) {
        maps[9] = (sulfur_graphics_material_map){shadows->shadow_atlas, SULFUR_GRAPHICS_FILTER_NEAREST};
    }
    float reflectance = pbr != NULL ? pbr->specular_reflectance : 0.f;
    if (pbr != NULL && pbr->layers.optics.ior != 0.f) {
        const double ior = pbr->layers.optics.ior;
        const double ratio = (ior - 1.) / (ior + 1.);
        reflectance = (float)(ratio * ratio);
    }
    const sulfur_graphics_map_sampling diffuse = material->diffuse_sampling;
    const sulfur_graphics_map_sampling opacity = material->opacity_sampling;
    const bool opacity_as_data = (data_maps & 16U) != 0U;
    const float exponent = traditional.specular_exponent > 0.f ?
        traditional.specular_exponent : 128.f * traditional.shininess;
    const sulfur_vec3f ambient = traditional.ambient_color;
    float tangent_offset = 0.f;
    if (geometry->tangent_offset != 0U && (maps[8].texture != NULL ||
        (pbr != NULL && (pbr->layers.anisotropy > 0.f ||
            pbr->layer_maps[SULFUR_PBR_CLEARCOAT_NORMAL].texture != NULL)))) {
        const sulfur_mat3f linear = {{model.m[0], model.m[1], model.m[2], model.m[4], model.m[5], model.m[6],
            model.m[8], model.m[9], model.m[10]}};
        tangent_offset = copysignf((float)geometry->tangent_offset, sulfur_mat3f_determinant(linear));
    }
    const struct sulfur_graphics_aux_vec4 values[] = {
        {{material->diffuse.x, material->diffuse.y, material->diffuse.z, material->opacity}},
        {{material->emissive.x, material->emissive.y, material->emissive.z,
          pbr != NULL ? pbr->emissive_intensity : traditional.ambient_intensity}},
        pbr != NULL ? (struct sulfur_graphics_aux_vec4){{pbr->metallic, pbr->roughness,
            reflectance, pbr->occlusion}} :
            (struct sulfur_graphics_aux_vec4){{traditional.specular.x, traditional.specular.y, traditional.specular.z, exponent}},
        pbr != NULL ? (struct sulfur_graphics_aux_vec4){{(float)pbr->metallic_channel,
            (float)pbr->roughness_channel, (float)pbr->occlusion_channel, pbr->normal_strength}} :
            (struct sulfur_graphics_aux_vec4){{ambient.x, ambient.y, ambient.z, !traditional.use_ambient_color ? 0.f :
                traditional.scale_ambient_color ? 2.f : 1.f}},
        {{lit ? (float)light_count : 0.f, (float)material->opacity_channel, exposure_ev, (float)tone_map}},
        {{camera.x, camera.y, camera.z, material->alpha_cutoff}},
        {{(float)presence, (float)premultiplied, (float)material->coverage,
          (float)((material->double_sided ? 1U : 0U) | (orthographic ? 2U : 0U) |
                  (diffuse.flip_v ? 4U : 0U) | (opacity.flip_v ? 8U : 0U) |
                  (opacity_as_data ? 16U : 0U) | (flip_v << 5U) |
                  (material->color_encoding == SULFUR_COLOR_LINEAR ? (1U << 14U) : 0U) |
                  (material->diffuse_map_replaces_color ? (1U << 15U) : 0U) |
                  (material->diffuse_map_replaces_alpha ? (1U << 16U) : 0U) |
                  (geometry->fog_depths != NULL ? (1U << 17U) : 0U) |
                  (material->vertex_color_linear ? (1U << 18U) : 0U))}},
        {{model.m[0], model.m[1], model.m[2], model.m[3]}},
        {{model.m[4], model.m[5], model.m[6], model.m[7]}},
        {{model.m[8], model.m[9], model.m[10], model.m[11]}},
        {{normal.m[0], normal.m[1], normal.m[2], pbr != NULL ? pbr->layers.anisotropy_rotation : (float)data_maps}},
        {{normal.m[3], normal.m[4], normal.m[5], 0.f}},
        {{normal.m[6], normal.m[7], normal.m[8], (float)environment_offset}},
        {{diffuse.transform ? diffuse.scale.x : 1.f, diffuse.transform ? diffuse.scale.y : 1.f,
          diffuse.transform ? diffuse.offset.x : 0.f, diffuse.transform ? diffuse.offset.y : 0.f}},
        {{opacity.transform ? opacity.scale.x : 1.f, opacity.transform ? opacity.scale.y : 1.f,
          opacity.transform ? opacity.offset.x : 0.f, opacity.transform ? opacity.offset.y : 0.f}},
    };
    bool basic_material = presence == 0U && !extra_sampling && tangent_offset == 0.f && shadows == NULL && environment == NULL;
    for (size_t i = 0U; i < light_count; ++i) {
        basic_material &= lights[i].type != SULFUR_GRAPHICS_LIGHT_AREA;
    }
    if (pbr != NULL) {
        const sulfur_pbr_layers *layers = &pbr->layers;
        basic_material &= !transmission && layers->clearcoat == 0.f && layers->anisotropy == 0.f &&
            layers->sheen_color.x == 0.f && layers->sheen_color.y == 0.f && layers->sheen_color.z == 0.f &&
            layers->optics.iridescence == 0.f && layers->optics.diffuse_transmission == 0.f;
    }
    size_t aux_start = target->aux_count;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < sizeof(values) / sizeof(values[0]) && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = graphics_add_aux(target, values[i], SULFUR_AUX_TAG_PLAIN);
    }
    if (pbr != NULL) {
        const unsigned pbr_maps[] = {1U, 5U, 6U, 7U, 8U};
        for (size_t i = 0U; i < sizeof(pbr_maps) / sizeof(pbr_maps[0]) && status == SULFUR_STATUS_SUCCESS; ++i) {
            const sulfur_graphics_map_sampling map = sampling[pbr_maps[i]];
            status = graphics_add_aux(target, (struct sulfur_graphics_aux_vec4){{
                map.transform ? map.scale.x : 1.f, map.transform ? map.scale.y : 1.f,
                map.transform ? map.offset.x : 0.f, map.transform ? map.offset.y : 0.f,
            }}, SULFUR_AUX_TAG_PLAIN);
        }
        const sulfur_pbr_layers *layers = &pbr->layers;
        const sulfur_pbr_optics *optics = &layers->optics;
        const float ior = optics->ior != 0.f ? optics->ior : 1.5f;
        const float film_ior = optics->iridescence_ior != 0.f ? optics->iridescence_ior : 1.3f;
        const sulfur_vec3f specular = layers->specular_enabled ? layers->specular_color : (sulfur_vec3f){1, 1, 1};
        const struct sulfur_graphics_aux_vec4 layer_values[] = {
            {{specular.x, specular.y, specular.z, layers->specular_enabled ? layers->specular_strength : 1.f}},
            {{layers->sheen_color.x, layers->sheen_color.y, layers->sheen_color.z, layers->sheen_roughness}},
            {{layers->clearcoat, layers->clearcoat_roughness, layers->clearcoat_normal_strength, layers->anisotropy}},
            {{transmission ? optics->transmission : 0.f, ior, optics->thickness, optics->dispersion}},
            {{optics->attenuation_color.x, optics->attenuation_color.y, optics->attenuation_color.z,
                optics->attenuation_distance}},
            {{optics->iridescence, film_ior, optics->iridescence_thickness_min_nm, optics->iridescence_thickness_max_nm}},
            {{(float)pbr->transmission_channel, (float)pbr->thickness_channel,
                (float)pbr->iridescence_channel, (float)pbr->iridescence_thickness_channel}},
            {{0.f, normal_scale}},
            {{optics->diffuse_transmission, optics->diffuse_transmission_color.x,
                optics->diffuse_transmission_color.y, optics->diffuse_transmission_color.z}},
            {{optics->scatter_strength, optics->scatter_color.x, optics->scatter_color.y, optics->scatter_color.z}},
            {{optics->scatter_anisotropy, 0.f, 0.f, 0.f}},
        };
        for (size_t i = 0U; i < sizeof(layer_values) / sizeof(*layer_values) && status == SULFUR_STATUS_SUCCESS; ++i) {
            status = graphics_add_aux(target, layer_values[i], SULFUR_AUX_TAG_PLAIN);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && target->aux_count - aux_start != material_header) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (lit) {
        for (size_t i = 0U; i < light_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            const sulfur_graphics_light *light = lights + i;
            sulfur_vec3d direction = {0}, up = {0};
            struct sulfur_graphics_aux_vec4 data[9] = {0};
            if (light->enabled) {
                status = graphics_validate_light(light, &direction, &up);
                if (status != SULFUR_STATUS_SUCCESS) {
                    break;
                }
                const bool spot = light->type == SULFUR_GRAPHICS_LIGHT_SPOT;
                const bool area = light->type == SULFUR_GRAPHICS_LIGHT_AREA;
                const bool positional = light->type == SULFUR_GRAPHICS_LIGHT_POINT || spot;
                const sulfur_vec3f axis = {(float)direction.x, (float)direction.y, (float)direction.z};
                const sulfur_vec3f source = positional || area ? light->position : axis;
                data[0] = (struct sulfur_graphics_aux_vec4){{light->color.x, light->color.y,
                    light->color.z, light->intensity}};
                data[1] = (struct sulfur_graphics_aux_vec4){{source.x, source.y, source.z, (float)light->type}};
                if (area) {
                    const uint32_t samples = light->area_samples != 0U ? light->area_samples : 16U;
                    const uint32_t flags = samples * 8U + (uint32_t)light->area_shape +
                        (light->area_double_sided ? 4U : 0U);
                    sulfur_vec3d right = {light->radius,0,0};
                    if (light->area_shape != SULFUR_GRAPHICS_AREA_SPHERE) {
                        const bool rectangle = light->area_shape == SULFUR_GRAPHICS_AREA_RECTANGLE;
                        right = sulfur_vec3d_scale(direction, rectangle ? .5 * light->width : light->radius);
                        up = sulfur_vec3d_scale(up, rectangle ? .5 * light->height : light->radius);
                    }
                    data[2] = (struct sulfur_graphics_aux_vec4){{(float)right.x, (float)right.y, (float)right.z, light->range}};
                    data[3] = (struct sulfur_graphics_aux_vec4){{(float)up.x, (float)up.y, (float)up.z, (float)flags}};
                } else if (positional) {
                    const float scale = light->profile.distance_scale > 0.f ? light->profile.distance_scale : 1.f;
                    const bool legacy_minimum = light->profile.intensity_unit == SULFUR_LIGHT_INTENSITY_LEGACY &&
                        light->profile.attenuation == SULFUR_LIGHT_INVERSE_SQUARE;
                    const bool linear_angle = light->profile.falloff == SULFUR_SPOT_LINEAR_ANGLE;
                    const float range = light->has_light_space ? light->local_range : light->range;
                    const float minimum = light->has_light_space ? light->local_minimum_distance : light->minimum_distance;
                    data[2] = (struct sulfur_graphics_aux_vec4){{range,
                        minimum > 0.f ? minimum : legacy_minimum ? 1.f / scale : 0.f,
                        spot ? (linear_angle ? light->inner_cone : fmaxf(0.f, cosf(light->inner_cone))) : 0.f,
                        spot ? (linear_angle ? light->outer_cone : fmaxf(0.f, cosf(light->outer_cone))) : 0.f}};
                    data[3] = (struct sulfur_graphics_aux_vec4){{axis.x, axis.y, axis.z, 0.f}};
                    if (light->has_light_space) {
                        for (size_t row = 0; row < 3; ++row) {
                            memcpy(data[6 + row].v, light->world_to_light.m + 3 * row, 3 * sizeof(float));
                        }
                    }
                }
                data[4] = (struct sulfur_graphics_aux_vec4){{light->profile.coefficients.x,
                    light->profile.coefficients.y, light->profile.coefficients.z, (float)light->profile.attenuation}};
                data[5] = (struct sulfur_graphics_aux_vec4){{light->profile.distance_scale > 0.f ?
                    light->profile.distance_scale : 1.f, (float)light->profile.falloff,
                    (float)(light->profile.color_encoding + 2U * light->profile.ambient_mode +
                        (light->range_limited ? 4U : 0U) + (light->has_light_space ? 8U : 0U) +
                        (light->profile.physical_material_unit != SULFUR_LIGHT_INTENSITY_LEGACY ? 16U : 0U)),
                    light->profile.ambient}};
                if (shadows != NULL && light->shadow_view_count != 0U && light->shadow_intensity > 0.f) {
                    data[3].v[3] = (float)(settings_offset + 2U * i);
                }
            }
            for (size_t j = 0U; j < sizeof(data) / sizeof(data[0]) && status == SULFUR_STATUS_SUCCESS; ++j) {
                status = graphics_add_aux(target, data[j], SULFUR_AUX_TAG_PLAIN);
            }
        }
    }
    if (shadows != NULL && status == SULFUR_STATUS_SUCCESS) {
        status = graphics_add_aux(target, (struct sulfur_graphics_aux_vec4){{
            -view.m[8], -view.m[9], -view.m[10], -view.m[11]}}, SULFUR_AUX_TAG_PLAIN);
        for (size_t i = 0U; i < shadows->shadow_view_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            const sulfur_graphics_shadow_view *shadow = &shadows->shadow_views[i];
            const sulfur_mat4f transform = sulfur_transform_compose_f32(shadow->projection, shadow->view);
            for (size_t row = 0U; row < 4U && status == SULFUR_STATUS_SUCCESS; ++row) {
                struct sulfur_graphics_aux_vec4 entry;
                memcpy(entry.v, transform.m + 4U * row, sizeof(entry.v));
                status = graphics_add_aux(target, entry, SULFUR_AUX_TAG_PLAIN);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = graphics_add_aux(target, (struct sulfur_graphics_aux_vec4){{(float)shadow->region.x,
                    (float)shadow->region.y, (float)shadow->region.width, (float)shadow->region.height}}, SULFUR_AUX_TAG_PLAIN);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = graphics_add_aux(target, (struct sulfur_graphics_aux_vec4){{shadow->split_near,
                    shadow->split_far, shadow->transition, 0.f}}, SULFUR_AUX_TAG_PLAIN);
            }
        }
        for (size_t i = 0U; i < light_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            const sulfur_graphics_light *light = &lights[i];
            const uint32_t radius = light->shadow_filter == SULFUR_GRAPHICS_SHADOW_PCF ? light->shadow_filter_radius : 0U;
            const struct sulfur_graphics_aux_vec4 settings[] = {
                {{(float)(camera_offset + 1U + 6ULL * light->first_shadow_view),
                    (float)light->shadow_view_count, (float)radius, light->shadow_intensity}},
                {{light->shadow_depth_bias, light->shadow_normal_bias, light->shadow_distance, (float)camera_offset}},
            };
            for (size_t j = 0U; j < 2U && status == SULFUR_STATUS_SUCCESS; ++j) {
                status = graphics_add_aux(target, settings[j], SULFUR_AUX_TAG_PLAIN);
            }
        }
    }
    if (environment != NULL && status == SULFUR_STATUS_SUCCESS) {
        const sulfur_graphics_environment_settings settings = *environment_settings;
        const float *m = settings.orientation.m;
        const struct sulfur_graphics_aux_vec4 entries[] = {
            {{m[0], m[1], m[2], settings.diffuse_intensity}},
            {{m[3], m[4], m[5], settings.specular_intensity}},
            {{m[6], m[7], m[8], settings.background_intensity}},
            {{settings.color.x, settings.color.y, settings.color.z, settings.intensity}},
            {{environment->background_only ? 0.f : (float)(environment->images[2].levels - 1U), background_rays != NULL,
              settings.include_ambient, background_rays != NULL ? (float)settings.background_map :
                reflection != NULL ? (float)reflection->images[2].levels : 0.f}},
        };
        const size_t count = sky_only ? sizeof(sky) / sizeof(sky[0]) : sizeof(entries) / sizeof(entries[0]);
        for (size_t i = 0U; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
            status = graphics_add_aux(target, sky_only ? sky[i] : entries[i], SULFUR_AUX_TAG_PLAIN);
        }
        if (background_rays != NULL) {
            for (size_t row = 0U; row < 3U && status == SULFUR_STATUS_SUCCESS; ++row) {
                struct sulfur_graphics_aux_vec4 entry;
                memcpy(entry.v, background_rays->m + 4U * row, sizeof(entry.v));
                status = graphics_add_aux(target, entry, SULFUR_AUX_TAG_PLAIN);
            }
        }
        if (background_rays != NULL && status == SULFUR_STATUS_SUCCESS) {
            status = graphics_add_aux(target, (struct sulfur_graphics_aux_vec4){{settings.background_roughness, settings.background_transparency}},
                SULFUR_AUX_TAG_PLAIN);
        }
        maps[10].texture = &environment->lifetime;
        if (reflection != NULL && reflection != environment) {
            maps[SULFUR_GRAPHICS_MATERIAL_MAP_COUNT].texture = &reflection->lifetime;
        }
    }
    uint32_t packed_material_offset = 0U;
    if (material_layout == GRAPHICS_MATERIAL_PACKED && status == SULFUR_STATUS_SUCCESS) {
        uint32_t coordinates[16] = {0}, coordinate_count = 0U;
        for (size_t i = 0U; i < sampling_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            if (uv_offsets[i] == 0U) {
                continue;
            }
            uint32_t index = 0U;
            while (index < coordinate_count && coordinates[index] != uv_offsets[i]) {
                ++index;
            }
            if (index == coordinate_count) {
                if (coordinate_count == sizeof(coordinates) / sizeof(*coordinates)) {
                    status = SULFUR_STATUS_UNSUPPORTED;
                    break;
                }
                coordinates[coordinate_count++] = uv_offsets[i];
            }
            uv_offsets[i] = index + 1U;
        }
        target->aux[aux_start + 27U].v[2] = (float)(target->aux_count - aux_start);
        target->aux[aux_start + 27U].v[3] = (float)coordinate_count;
        for (uint32_t i = 0U; i < coordinate_count && status == SULFUR_STATUS_SUCCESS; i += 4U) {
            status = graphics_add_aux(target, (struct sulfur_graphics_aux_vec4){{
                (float)coordinates[i], (float)coordinates[i + 1U], (float)coordinates[i + 2U], (float)coordinates[i + 3U],
            }}, SULFUR_AUX_TAG_PLAIN);
        }
        packed_material_offset = (uint32_t)(target->aux_count - aux_start);
        for (unsigned i = 0U; i < SULFUR_PBR_LAYER_MAP_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
            const uint32_t slot = SULFUR_GRAPHICS_BASE_MATERIAL_SAMPLING_COUNT + i;
            const sulfur_graphics_material_map map = maps[SULFUR_GRAPHICS_BASE_MATERIAL_MAP_COUNT + i];
            const VkSamplerCreateInfo sampler = graphics_material_sampler_info(sampling[slot], map);
            const uint32_t flags = (sampler.magFilter == VK_FILTER_LINEAR ? 1U : 0U) |
                (sampler.minFilter == VK_FILTER_LINEAR ? 2U : 0U) |
                (sampler.mipmapMode == VK_SAMPLER_MIPMAP_MODE_LINEAR ? 4U : 0U) |
                ((uint32_t)sampler.addressModeU << 3U) | ((uint32_t)sampler.addressModeV << 5U);
            status = graphics_add_aux(target, (struct sulfur_graphics_aux_vec4){0}, SULFUR_AUX_TAG_PLAIN);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = graphics_add_aux(target, (struct sulfur_graphics_aux_vec4){{
                    (float)flags, 0.f, sampler.minLod, sampler.maxLod,
                }}, SULFUR_AUX_TAG_PLAIN);
            }
        }
    }
    if ((extra_sampling || tangent_offset != 0.f) && status == SULFUR_STATUS_SUCCESS) {
        target->aux[aux_start+11U].v[3] = (float)(target->aux_count-aux_start);
        const struct sulfur_graphics_aux_vec4 strengths = {{material->bump_strength,traditional.normal_strength,
            (float)(traditional.shininess_channel_set ? traditional.shininess_channel : SULFUR_GRAPHICS_OPACITY_RED),
            (float)material->bump_channel}};
        status = graphics_add_aux(target,strengths,SULFUR_AUX_TAG_PLAIN);
        for (size_t i = 0U; i < sampling_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            const sulfur_graphics_map_sampling map = sampling[i];
            sulfur_mat3f uv = map.transform ? sulfur_texture_transform_matrix(map.uv_transform) : sulfur_mat3f_identity();
            if (map.apply_appearance_transform) {
                uv = sulfur_mat3f_multiply(sulfur_texture_transform_matrix(map.appearance_transform), uv);
            }
            status = graphics_add_aux(target,(struct sulfur_graphics_aux_vec4){{uv.m[0],uv.m[4],uv.m[2],uv.m[5]}},
                SULFUR_AUX_TAG_PLAIN);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = graphics_add_aux(target,(struct sulfur_graphics_aux_vec4){{
                    map.value_range ? map.value_base : 0.f,map.value_range ? map.value_gain : 1.f,
                    map.nearest_u,map.nearest_v,
                }},SULFUR_AUX_TAG_PLAIN);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = graphics_add_aux(target,(struct sulfur_graphics_aux_vec4){{uv.m[1],uv.m[3],(float)uv_offsets[i],i == 8U ? tangent_offset :
                    i >= SULFUR_GRAPHICS_BASE_MATERIAL_SAMPLING_COUNT && map.flip_v ? 1.f : 0.f}},SULFUR_AUX_TAG_PLAIN);
            }
        }
    }
    if (fog != NULL && fog->fog.enabled && fog->fog.visibility_range > 0 && status == SULFUR_STATUS_SUCCESS) {
        sulfur_mat4f inverse;
        const sulfur_status inverted = sulfur_mat4f_inverse(view,&inverse);
        if (inverted != SULFUR_STATUS_SUCCESS) {
            status = inverted;
        } else if (!sulfur_fog_valid(&fog->fog)) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        } else {
            const float *m = fog->world_to_fog.m;
            const struct sulfur_graphics_aux_vec4 entries[] = {
                {{fog->fog.color.x,fog->fog.color.y,fog->fog.color.z,fog->fog.visibility_range}},
                {{m[0],m[1],m[2],(float)fog->fog.mode}},
                {{m[3],m[4],m[5],0}}, {{m[6],m[7],m[8],0}},
                {{inverse.m[3],inverse.m[7],inverse.m[11],0}},
            };
            target->aux[aux_start + 4U].v[1] += 8.f * (float)(target->aux_count-aux_start);
            for (size_t j = 0; j < sizeof(entries)/sizeof(entries[0]) && status == SULFUR_STATUS_SUCCESS; ++j) {
                status = graphics_add_aux(target,entries[j],SULFUR_AUX_TAG_PLAIN);
            }
        }
    }
    if (transmission && status == SULFUR_STATUS_SUCCESS) {
        sulfur_mat4f world_to_clip;
        uint32_t pipeline_state;
        status = graphics_spatial_transform(target, sulfur_mat4f_identity(), view, projection, depth,
            &world_to_clip, &pipeline_state);
        target->aux[aux_start + 27U].v[0] = (float)(target->aux_count - aux_start);
        for (size_t row = 0U; row < 4U && status == SULFUR_STATUS_SUCCESS; ++row) {
            struct sulfur_graphics_aux_vec4 entry;
            memcpy(entry.v, world_to_clip.m + 4U * row, sizeof(entry.v));
            status = graphics_add_aux(target, entry, SULFUR_AUX_TAG_PLAIN);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = graphics_add_aux(target, (struct sulfur_graphics_aux_vec4){{
                (float)target->width * target->scale, (float)target->height * target->scale,
            }}, SULFUR_AUX_TAG_PLAIN);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_spatial(target, geometry, (sulfur_graphics_color){1, 1, 1, 1},
                                               model, view, projection, depth);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        target->aux_count = aux_start;
        return status;
    }
    struct sulfur_graphics_draw *draw = &target->draws[target->draw_count - 1U];
    draw->topology = topology;
    draw->first_index = first_index;
    draw->index_count = index_count;
    draw->use_material = true;
    memcpy(draw->material_samplers, material_samplers, sizeof(material_samplers));
    draw->material_layout = material_layout;
    draw->transmission = transmission;
    draw->basic_material = basic_material;
    draw->blended_material = material->coverage == SULFUR_GRAPHICS_COVERAGE_BLENDED;
    draw->environment_background = background_rays != NULL;
    draw->material_data_maps = data_maps;
    draw->packed_material_offset = packed_material_offset;
    draw->material_shading = material->shading;
    draw->environment = environment;
    draw->reflection = reflection;
    draw->aux_offset = (uint32_t)aux_start;
    memcpy(draw->material_maps, maps, sizeof(maps));
    for (size_t i = 0U; i < SULFUR_GRAPHICS_MATERIAL_REFERENCE_COUNT; ++i) {
        if (maps[i].texture != NULL) {
            ++maps[i].texture->frame_references;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status graphics_apply_soft_fade(sulfur_graphics_target *target, size_t first_draw,
    const sulfur_graphics_soft_fade *soft, sulfur_mat4f projection)
{
    if (soft->min_distance == 0.f && soft->max_distance == 0.f) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (!isfinite(soft->min_distance) || !isfinite(soft->max_distance) || soft->min_distance < 0.f ||
        soft->max_distance <= soft->min_distance) {
        status = SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const float scale = 1.f / (soft->max_distance - soft->min_distance);
    for (size_t i = first_draw; status == SULFUR_STATUS_SUCCESS && i < target->draw_count; ++i) {
        const struct sulfur_graphics_draw *draw = &target->draws[i];
        if (!draw->use_material || draw->transmission || draw->shadow_depth || target->shadow_atlas) {
            status = SULFUR_STATUS_UNSUPPORTED;
        } else if (target->depth_image != VK_NULL_HANDLE && !target->depth_copyable) {
            status = SULFUR_STATUS_UNSUPPORTED;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_release_draws_from(target, first_draw);
        return status;
    }
    for (size_t i = first_draw; i < target->draw_count; ++i) {
        struct sulfur_graphics_draw *draw = &target->draws[i];
        draw->soft = true;
        draw->soft_projection[0] = projection.m[11] * scale;
        draw->soft_projection[1] = projection.m[15] * scale;
        draw->soft_projection[2] = projection.m[14];
        draw->soft_projection[3] = projection.m[10];
        draw->soft_offset = -soft->min_distance * scale;
        float *material_flags = &target->aux[draw->aux_offset + 6U].v[3];
        *material_flags = (float)((uint32_t)*material_flags | (1U << 22U));
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_draw_instances(sulfur_graphics_target *target, size_t first_draw,
    const sulfur_mat4f *models, const sulfur_graphics_instance_style *styles, uint32_t count,
    sulfur_mat4f view, sulfur_mat4f projection, sulfur_coverage original_coverage)
{
    if (first_draw == target->draw_count) {
        return SULFUR_STATUS_SUCCESS;
    }
    const uint32_t stride = styles == NULL ? 6 : 8;
    if (target->aux_count > UINT32_MAX || count > (UINT32_MAX - target->aux_count) / stride ||
        (target->aux_count + (uint64_t)stride * count) * sizeof(struct sulfur_graphics_aux_vec4) >
            target->context->device->info->limits.max_storage_buffer_range) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_mat4f transform;
    uint32_t pipeline_state;
    const sulfur_status transformed = graphics_spatial_transform(target, sulfur_mat4f_identity(), view, projection,
        (sulfur_graphics_depth_state){0}, &transform, &pipeline_state);
    if (transformed != SULFUR_STATUS_SUCCESS) {
        return transformed;
    }
    const size_t start = target->aux_count;
    bool needs_normal = false;
    for (size_t i = first_draw; i < target->draw_count && !needs_normal; ++i) {
        needs_normal = target->draws[i].material_shading != SULFUR_GRAPHICS_SHADING_UNLIT;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const sulfur_mat4f model = models[i];
        sulfur_mat3f normal = sulfur_mat3f_identity();
        float normal_scale = 1.f;
        if (!sulfur_transform_is_affine_f32(model)) {
            target->aux_count = start;
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (needs_normal) {
            const sulfur_status status = graphics_normal_matrix(model, &normal, &normal_scale);
            if (status != SULFUR_STATUS_SUCCESS) {
                target->aux_count = start;
                return status;
            }
        }
        for (unsigned row = 0; row < stride; ++row) {
            struct sulfur_graphics_aux_vec4 value = {0};
            if (row < 3) {
                memcpy(value.v, model.m + 4 * row, 4 * sizeof(float));
            } else if (row < 6) {
                memcpy(value.v, normal.m + 3 * (row - 3), 3 * sizeof(float));
                if (row == 3) {
                    value.v[3] = normal_scale;
                }
            } else {
                const sulfur_vec4f style = row == 6 ? styles[i].tint : styles[i].uv;
                value = (struct sulfur_graphics_aux_vec4){{style.x, style.y, style.z, style.w}};
            }
            const sulfur_status status = graphics_add_aux(target, value, SULFUR_AUX_TAG_PLAIN);
            if (status != SULFUR_STATUS_SUCCESS) {
                target->aux_count = start;
                return status;
            }
        }
    }
    for (size_t i = first_draw; i < target->draw_count; ++i) {
        struct sulfur_graphics_draw *draw = &target->draws[i];
        draw->instance_count = count;
        draw->instance_data_offset = (uint32_t)(start - draw->aux_offset);
        draw->instance_data_stride = stride;
        if (styles != NULL) {
            float *material_flags = &target->aux[draw->aux_offset + 6U].v[3];
            *material_flags = (float)((uint32_t)*material_flags | (1U << 19U) |
                (original_coverage == SULFUR_COVERAGE_MASKED ? 1U << 20U : 0U) |
                (original_coverage == SULFUR_COVERAGE_OPAQUE ? 1U << 21U : 0U));
        }
        draw->transform = transform;
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool graphics_shadow_region_valid(sulfur_graphics_image_region region, uint32_t width, uint32_t height)
{
    return region.width != 0U && region.height != 0U && region.x < width && region.y < height &&
        region.width <= width - region.x && region.height <= height - region.y;
}

static bool graphics_shadow_region_equal(sulfur_graphics_image_region a, sulfur_graphics_image_region b)
{
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

static bool graphics_shadow_region_overlap(sulfur_graphics_image_region a, sulfur_graphics_image_region b)
{
    return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height && b.y < a.y + a.height;
}

static bool graphics_shadow_projection_equal(const sulfur_graphics_shadow_view *a,
    const sulfur_graphics_shadow_view *b)
{
    return graphics_shadow_region_equal(a->region, b->region) &&
        memcmp(a->view.m, b->view.m, sizeof(a->view.m)) == 0 &&
        memcmp(a->projection.m, b->projection.m, sizeof(a->projection.m)) == 0 &&
        a->caster_distance == b->caster_distance && (a->caster_distance == 0.f ||
        (a->caster_origin.x == b->caster_origin.x && a->caster_origin.y == b->caster_origin.y &&
         a->caster_origin.z == b->caster_origin.z));
}

sulfur_status sulfur_graphics_shadow_pack(uint32_t width, uint32_t height,
    sulfur_graphics_shadow_view *views, size_t view_count)
{
    if (width == 0U || height == 0U || (views == NULL && view_count != 0U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (unsigned pass = 0U; pass < 2U; ++pass) {
        uint32_t x = 0U, y = 0U, row_height = 0U;
        for (size_t i = 0U; i < view_count; ++i) {
            sulfur_graphics_image_region region = views[i].region;
            if (region.width == 0U || region.height == 0U || region.width > width || region.height > height) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            if (region.width > width - x) {
                y += row_height;
                x = row_height = 0U;
            }
            if (region.height > height - y) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            if (pass != 0U) {
                views[i].region.x = x;
                views[i].region.y = y;
            }
            x += region.width;
            if (region.height > row_height) {
                row_height = region.height;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_shadow_invalidate(sulfur_graphics_target *atlas,
    const sulfur_graphics_image_region *region)
{
    if (atlas == NULL || !atlas->shadow_atlas || (region != NULL &&
        !graphics_shadow_region_valid(*region, atlas->extent.width, atlas->extent.height))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0U; i < atlas->shadow_region_count; ++i) {
        struct sulfur_graphics_shadow_region *entry = &atlas->shadow_regions[i];
        if (region == NULL || graphics_shadow_region_overlap(*region, entry->view.region)) {
            entry->dirty = true;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static uint64_t graphics_shadow_hash(uint64_t hash, const void *values, size_t length)
{
    const unsigned char *bytes = values;
    for (size_t i = 0U; i < length; ++i) {
        hash = (hash ^ bytes[i]) * UINT64_C(1099511628211);
    }
    return hash;
}

static bool graphics_shadow_caster_visible(const sulfur_graphics_shadow_caster *caster,
    sulfur_mat4f view_projection, const sulfur_graphics_shadow_view *view)
{
    const sulfur_graphics_geometry *geometry = caster->geometry;
    if (view->caster_distance > 0.f && caster->model.m[12] == 0.f && caster->model.m[13] == 0.f &&
        caster->model.m[14] == 0.f && caster->model.m[15] == 1.f) {
        const double origin[] = {view->caster_origin.x, view->caster_origin.y, view->caster_origin.z};
        double distance_squared = 0.0;
        for (size_t axis = 0U; axis < 3U; ++axis) {
            double minimum = caster->model.m[4U * axis + 3U], maximum = minimum;
            for (size_t column = 0U; column < 3U; ++column) {
                const double slope = caster->model.m[4U * axis + column];
                const double a = slope * geometry->bounds_min[column];
                const double b = slope * geometry->bounds_max[column];
                minimum += fmin(a, b);
                maximum += fmax(a, b);
            }
            const double delta = fmax(0.0, fmax(minimum - origin[axis], origin[axis] - maximum));
            distance_squared += delta * delta;
        }
        if (distance_squared > (double)view->caster_distance * view->caster_distance) {
            return false;
        }
    }
    const sulfur_mat4f transform = sulfur_transform_compose_f32(view_projection, caster->model);
    const float planes[][4] = {
        {transform.m[12] + transform.m[0], transform.m[13] + transform.m[1],
         transform.m[14] + transform.m[2], transform.m[15] + transform.m[3]},
        {transform.m[12] - transform.m[0], transform.m[13] - transform.m[1],
         transform.m[14] - transform.m[2], transform.m[15] - transform.m[3]},
        {transform.m[12] + transform.m[4], transform.m[13] + transform.m[5],
         transform.m[14] + transform.m[6], transform.m[15] + transform.m[7]},
        {transform.m[12] - transform.m[4], transform.m[13] - transform.m[5],
         transform.m[14] - transform.m[6], transform.m[15] - transform.m[7]},
        {transform.m[8], transform.m[9], transform.m[10], transform.m[11]},
        {transform.m[12] - transform.m[8], transform.m[13] - transform.m[9],
         transform.m[14] - transform.m[10], transform.m[15] - transform.m[11]},
    };
    for (size_t i = 0U; i < sizeof(planes) / sizeof(planes[0]); ++i) {
        double distance = planes[i][3];
        for (size_t axis = 0U; axis < 3U; ++axis) {
            const float normal = planes[i][axis];
            distance += (double)normal * (normal >= 0.f ? geometry->bounds_max[axis] : geometry->bounds_min[axis]);
        }
        if (distance < 0.0) {
            return false;
        }
    }
    return true;
}

static bool graphics_shadow_caster_skipped(const sulfur_graphics_shadow_caster *caster)
{
    return caster->skip || (caster->material != NULL &&
        caster->material->coverage == SULFUR_GRAPHICS_COVERAGE_BLENDED);
}

static uint64_t graphics_shadow_caster_hash(uint64_t hash, const sulfur_graphics_shadow_caster *caster)
{
    const sulfur_graphics_material *material = caster->material;
    const sulfur_graphics_geometry *geometry = caster->geometry;
    const uint64_t state[] = {geometry->revision,
        geometry->shared_buffers ? geometry->vertices->content_revision : 0U,
        geometry->shared_buffers && geometry->indices != NULL ? geometry->indices->content_revision : 0U,
        geometry->indirect != NULL ? geometry->indirect->content_revision : 0U,
        !caster->cull_explicit && material != NULL && material->double_sided ?
            SULFUR_GRAPHICS_CULL_NONE : (uint32_t)caster->cull,
        caster->clockwise_front, caster->first_index, caster->index_count};
    hash = graphics_shadow_hash(hash, state, sizeof(state));
    hash = graphics_shadow_hash(hash, caster->model.m, sizeof(caster->model.m));
    if (material != NULL && material->coverage == SULFUR_GRAPHICS_COVERAGE_MASKED) {
        const sulfur_graphics_material_map maps[] = {material->diffuse_map, material->opacity_map};
        const sulfur_graphics_map_sampling samplers[] = {material->diffuse_sampling, material->opacity_sampling};
        const float coverage[] = {material->opacity, material->alpha_cutoff, (float)material->opacity_channel,
            material->diffuse_map_replaces_alpha};
        hash = graphics_shadow_hash(hash, coverage, sizeof(coverage));
        for (size_t i = 0U; i < 2U; ++i) {
            const sulfur_graphics_map_sampling sampling = samplers[i];
            const uint64_t map_state[] = {maps[i].texture != NULL ? maps[i].texture->revision : 0U,
                (uint32_t)maps[i].filter, sampling.flip_v, sampling.repeat, sampling.wrap_u, sampling.wrap_v, sampling.transform,
                sampling.value_range,sampling.nearest_u,sampling.nearest_v,sampling.texcoord_set,
                sampling.sampler.wrap_u,sampling.sampler.wrap_v,sampling.sampler.magnification,
                sampling.sampler.minification,sampling.sampler.mipmap,sampling.sampler.mipmapped,sampling.sampler.lod_limits};
            hash = graphics_shadow_hash(hash, map_state, sizeof(map_state));
            if (sampling.sampler.lod_limits) {
                const float lod[] = {sampling.sampler.min_lod, sampling.sampler.max_lod};
                hash = graphics_shadow_hash(hash, lod, sizeof(lod));
            }
            if (sampling.apply_appearance_transform) {
                const sulfur_mat3f outer = sulfur_texture_transform_matrix(sampling.appearance_transform);
                hash = graphics_shadow_hash(hash, outer.m, sizeof(outer.m));
            }
            if (sampling.transform) {
                const float transform[] = {sampling.scale.x, sampling.scale.y, sampling.offset.x, sampling.offset.y,
                    sampling.center.x, sampling.center.y, sampling.rotation};
                hash = graphics_shadow_hash(hash, transform, sizeof(transform));
            }
            if (sampling.value_range) {
                const float range[] = {sampling.value_base,sampling.value_gain};
                hash = graphics_shadow_hash(hash,range,sizeof(range));
            }
        }
    }
    return hash;
}

uint64_t sulfur_graphics_shadow_content_hash(const sulfur_graphics_shadow_view *views, size_t view_count,
    const sulfur_graphics_shadow_caster *casters, size_t caster_count)
{
    uint64_t hash = UINT64_C(14695981039346656037);
    for (size_t i = 0U; i < view_count; ++i) {
        const sulfur_graphics_shadow_view *view = &views[i];
        hash = graphics_shadow_hash(hash,view->view.m,sizeof(view->view.m));
        hash = graphics_shadow_hash(hash,view->projection.m,sizeof(view->projection.m));
        const uint32_t region[] = {view->region.x,view->region.y,view->region.width,view->region.height,view->update};
        const float bounds[] = {view->split_near,view->split_far,view->transition,view->caster_origin.x,
            view->caster_origin.y,view->caster_origin.z,view->caster_distance};
        hash = graphics_shadow_hash(hash,region,sizeof(region));
        hash = graphics_shadow_hash(hash,bounds,sizeof(bounds));
    }
    for (size_t i = 0U; i < caster_count; ++i) hash = graphics_shadow_caster_hash(hash,&casters[i]);
    return hash;
}

sulfur_status sulfur_graphics_shadow_render(sulfur_graphics_target *atlas,
    const sulfur_graphics_shadow_view *views, size_t view_count,
    const sulfur_graphics_shadow_caster *casters, size_t caster_count)
{
    if (atlas == NULL || !atlas->shadow_atlas || view_count > 384U ||
        (view_count != 0U && views == NULL) || (caster_count != 0U && casters == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (atlas->frame_active || atlas->offscreen_texture->frame_references != 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (view_count == 0U) {
        if (atlas->shadow_region_count != 0U) {
            graphics_texture_invalidate(atlas->offscreen_texture);
        }
        atlas->shadow_region_count = 0U;
        return SULFUR_STATUS_SUCCESS;
    }
    for (size_t i = 0U; i < view_count; ++i) {
        const sulfur_graphics_shadow_view *view = &views[i];
        if (!graphics_shadow_region_valid(view->region, atlas->extent.width, atlas->extent.height) ||
            view->update < SULFUR_GRAPHICS_SHADOW_EVERY_FRAME || view->update > SULFUR_GRAPHICS_SHADOW_MANUAL ||
            !isfinite(view->split_near) || !isfinite(view->split_far) || !isfinite(view->transition) ||
            view->split_near < 0.f || view->split_far < view->split_near || view->transition < 0.f ||
            view->transition > view->split_far - view->split_near ||
            !isfinite(view->caster_distance) || view->caster_distance < 0.f ||
            (view->caster_distance > 0.f && (!isfinite(view->caster_origin.x) ||
                !isfinite(view->caster_origin.y) || !isfinite(view->caster_origin.z)))) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        for (size_t j = 0U; j < i; ++j) {
            if (graphics_shadow_region_overlap(view->region, views[j].region)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        for (size_t j = 0U; j < 16U; ++j) {
            if (!isfinite(view->view.m[j]) || !isfinite(view->projection.m[j])) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
    }
    for (size_t i = 0U; i < caster_count; ++i) {
        const sulfur_graphics_shadow_caster *caster = &casters[i];
        if (graphics_shadow_caster_skipped(caster)) {
            continue;
        }
        const sulfur_graphics_geometry *geometry = caster->geometry;
        const sulfur_graphics_material *material = caster->material;
        if (geometry == NULL || geometry->context != atlas->context ||
            caster->cull < SULFUR_GRAPHICS_CULL_NONE || caster->cull > SULFUR_GRAPHICS_CULL_BACK ||
            caster->first_index > geometry->index_count ||
            caster->index_count > geometry->index_count - caster->first_index ||
            (caster->first_index != 0U && caster->first_index == geometry->index_count) ||
            (material != NULL && sulfur_graphics_material_validate(material) != SULFUR_STATUS_SUCCESS)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        for (size_t j = 0U; j < 16U; ++j) {
            if (!isfinite(caster->model.m[j])) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
    }
    sulfur_status status = graphics_reserve((void **)&atlas->shadow_updates, &atlas->shadow_update_capacity,
        view_count, sizeof(*atlas->shadow_updates));
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    atlas->shadow_update_count = view_count;
    status = sulfur_graphics_begin(atlas, atlas->extent.width, atlas->extent.height, 1U);
    if (status != SULFUR_STATUS_SUCCESS) {
        atlas->shadow_update_count = 0U;
        return status;
    }
    bool changed = false;
    for (size_t i = 0U; i < view_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_graphics_shadow_view *view = &views[i];
        const struct sulfur_graphics_shadow_region *cached = NULL;
        for (size_t j = 0U; j < atlas->shadow_region_count; ++j) {
            if (graphics_shadow_projection_equal(view, &atlas->shadow_regions[j].view)) {
                cached = &atlas->shadow_regions[j];
                break;
            }
        }
        const sulfur_mat4f view_projection = sulfur_transform_compose_f32(view->projection, view->view);
        struct sulfur_graphics_shadow_region *update = &atlas->shadow_updates[i];
        *update = (struct sulfur_graphics_shadow_region){.view = *view, .first_draw = atlas->draw_count};
        if (view->update == SULFUR_GRAPHICS_SHADOW_WHEN_INVALIDATED) {
            update->signature = UINT64_C(14695981039346656037);
            for (size_t j = 0U; j < caster_count; ++j) {
                if (!graphics_shadow_caster_skipped(&casters[j]) && graphics_shadow_caster_visible(&casters[j], view_projection, view)) {
                    update->signature = graphics_shadow_caster_hash(update->signature, &casters[j]);
                }
            }
        }
        update->dirty = cached == NULL || cached->dirty || view->update == SULFUR_GRAPHICS_SHADOW_EVERY_FRAME ||
            (view->update == SULFUR_GRAPHICS_SHADOW_WHEN_INVALIDATED &&
             (cached->view.update != view->update || cached->signature != update->signature));
        if (!update->dirty) {
            continue;
        }
        changed = true;
        for (size_t j = 0U; j < caster_count && status == SULFUR_STATUS_SUCCESS; ++j) {
            const sulfur_graphics_shadow_caster *caster = &casters[j];
            if (graphics_shadow_caster_skipped(caster) || !graphics_shadow_caster_visible(caster, view_projection, view)) {
                continue;
            }
            const sulfur_graphics_material *source = caster->material;
            sulfur_graphics_material material;
            (void)sulfur_graphics_material_init(&material, SULFUR_GRAPHICS_SHADING_UNLIT);
            if (source != NULL && source->coverage == SULFUR_GRAPHICS_COVERAGE_MASKED) {
                material.coverage = source->coverage;
                material.opacity = source->opacity;
                material.alpha_cutoff = source->alpha_cutoff;
                material.diffuse_map = source->diffuse_map;
                material.diffuse_map_replaces_alpha = source->diffuse_map_replaces_alpha;
                material.opacity_map = source->opacity_map;
                material.diffuse_sampling = source->diffuse_sampling;
                material.opacity_sampling = source->opacity_sampling;
                material.opacity_channel = source->opacity_channel;
            }
            const sulfur_graphics_image_region region = view->region;
            atlas->clip[0] = (float)region.x;
            atlas->clip[1] = (float)region.y;
            atlas->clip[2] = (float)(region.x + region.width);
            atlas->clip[3] = (float)(region.y + region.height);
            const sulfur_graphics_depth_state depth = {.test = true, .write = true,
                .cull = !caster->cull_explicit && source != NULL && source->double_sided ?
                    SULFUR_GRAPHICS_CULL_NONE : caster->cull,
                .clockwise_front = caster->clockwise_front};
            const uint32_t count = caster->index_count == 0U ? caster->geometry->index_count - caster->first_index :
                caster->index_count;
            if (material.coverage == SULFUR_GRAPHICS_COVERAGE_MASKED) {
                status = graphics_draw_material_range(atlas, caster->geometry, &material, NULL, 0.f,
                    SULFUR_GRAPHICS_TONE_MAP_NONE, NULL, NULL, NULL, NULL, NULL, NULL, 0U, caster->model, view->view, view->projection,
                    depth, caster->geometry->topology, caster->first_index, count);
            } else {
                status = sulfur_graphics_draw_spatial(atlas, caster->geometry, (sulfur_graphics_color){1, 1, 1, 1},
                    caster->model, view->view, view->projection, depth);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                struct sulfur_graphics_draw *draw = &atlas->draws[atlas->draw_count - 1U];
                draw->shadow_depth = true;
                draw->first_index = caster->first_index;
                draw->index_count = count;
            }
        }
        update->end_draw = atlas->draw_count;
    }
    if (status == SULFUR_STATUS_SUCCESS && changed) {
        status = sulfur_graphics_end(atlas);
    } else {
        sulfur_graphics_target_cancel_frame(atlas);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        if (!changed && view_count < atlas->shadow_region_count) {
            graphics_texture_invalidate(atlas->offscreen_texture);
        }
        for (size_t i = 0U; i < view_count; ++i) {
            atlas->shadow_updates[i].dirty = false;
        }
        struct sulfur_graphics_shadow_region *previous = atlas->shadow_regions;
        const size_t capacity = atlas->shadow_region_capacity;
        atlas->shadow_regions = atlas->shadow_updates;
        atlas->shadow_region_count = view_count;
        atlas->shadow_region_capacity = atlas->shadow_update_capacity;
        atlas->shadow_updates = previous;
        atlas->shadow_update_capacity = capacity;
    }
    atlas->shadow_update_count = 0U;
    return status;
}

sulfur_status sulfur_graphics_draw_material_range(sulfur_graphics_target *target,
    sulfur_graphics_geometry *geometry, const sulfur_graphics_material *material,
    const sulfur_graphics_light *lights, size_t light_count, sulfur_mat4f model,
    sulfur_mat4f view, sulfur_mat4f projection, sulfur_graphics_depth_state depth,
    sulfur_graphics_topology topology, uint32_t first_index, uint32_t index_count)
{
    return graphics_draw_material_range(target, geometry, material, NULL, 0.f,
        SULFUR_GRAPHICS_TONE_MAP_NONE, NULL, NULL, NULL, NULL, NULL, lights, light_count, model, view, projection, depth,
        topology, first_index, index_count);
}

sulfur_status sulfur_graphics_draw_lit_range(sulfur_graphics_target *target,
    sulfur_graphics_geometry *geometry, const sulfur_graphics_lit_material *material,
    const sulfur_graphics_lighting *lighting, sulfur_mat4f model, sulfur_mat4f view,
    sulfur_mat4f projection, sulfur_graphics_depth_state depth,
    sulfur_graphics_topology topology, uint32_t first_index, uint32_t index_count)
{
    if (target == NULL || sulfur_graphics_lit_material_validate(material) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_graphics_lighting defaults = {0};
    if (lighting == NULL) {
        lighting = &defaults;
    }
    if (lighting->environment != NULL || lighting->environment_brdf != NULL || lighting->environment_specular_levels != 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (lighting->light_count > 64U || (lighting->light_count != 0U && lighting->lights == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const bool pbr = material->surface.shading == SULFUR_GRAPHICS_SHADING_PBR;
    const bool hdr = target->format == VK_FORMAT_R32G32B32A32_SFLOAT;
    const bool environment = material->surface.shading != SULFUR_GRAPHICS_SHADING_UNLIT &&
        (lighting->environment_map != NULL || material->surface.reflection_environment != NULL);
    if ((pbr || environment) && !graphics_output_valid(lighting->exposure_ev, lighting->tone_map)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_graphics_lighting *shadows = NULL;
    if (material->receive_shadows && material->surface.shading != SULFUR_GRAPHICS_SHADING_UNLIT &&
        lighting->shadow_atlas != NULL) {
        const sulfur_graphics_texture *atlas = lighting->shadow_atlas;
        if (!atlas->shadow || lighting->shadow_views == NULL || lighting->shadow_view_count == 0U ||
            lighting->shadow_view_count > 384U) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        sulfur_status status = graphics_validate_composite_tex(target, atlas);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        for (size_t i = 0U; i < lighting->light_count; ++i) {
            const sulfur_graphics_light *light = &lighting->lights[i];
            if (!light->enabled || (light->intensity == 0.f && (light->profile.ambient == 0.f ||
                light->profile.ambient_mode != SULFUR_LIGHT_AMBIENT_INDEPENDENT)) ||
                light->shadow_view_count == 0U || light->shadow_intensity == 0.f) {
                continue;
            }
            const size_t first = light->first_shadow_view;
            status = sulfur_graphics_light_validate(light);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            if (first >= lighting->shadow_view_count ||
                light->shadow_view_count > lighting->shadow_view_count - first) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            for (size_t j = 0U; j < light->shadow_view_count; ++j) {
                const sulfur_graphics_shadow_view *view = &lighting->shadow_views[first + j];
                const sulfur_graphics_target *owner = atlas->owner_target;
                bool rendered = false;
                for (size_t k = 0U; k < owner->shadow_region_count && !rendered; ++k) {
                    const sulfur_graphics_shadow_view *cached = &owner->shadow_regions[k].view;
                    rendered = graphics_shadow_projection_equal(view, cached) && view->split_near == cached->split_near &&
                        view->split_far == cached->split_far && view->transition == cached->transition;
                }
                if (!rendered || (light->type == SULFUR_GRAPHICS_LIGHT_DIRECTIONAL && light->shadow_view_count > 1U &&
                    (view->split_far <= view->split_near || (j != 0U && view->split_near != lighting->shadow_views[first + j - 1U].split_far)))) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
            }
            shadows = lighting;
        }
    }
    return graphics_draw_material_range(target, geometry, &material->surface, pbr ? material : NULL,
        hdr ? 0.f : lighting->exposure_ev, hdr ? SULFUR_GRAPHICS_TONE_MAP_NONE : lighting->tone_map,
        shadows, lighting->environment_map, lighting->environment_settings, NULL, lighting->fog, lighting->lights,
        lighting->light_count, model, view, projection, depth, topology, first_index, index_count);
}

sulfur_status sulfur_graphics_draw_environment(sulfur_graphics_target *target,
    sulfur_graphics_environment *environment, const sulfur_graphics_environment_settings *settings,
    sulfur_mat4f view, sulfur_mat4f projection, float exposure_ev, sulfur_graphics_tone_map tone_map)
{
    if (target == NULL || !target->frame_active || environment == NULL ||
        target->context != environment->lifetime.context || view.m[12] != 0.f || view.m[13] != 0.f ||
        view.m[14] != 0.f || view.m[15] != 1.f || !graphics_output_valid(exposure_ev, tone_map) ||
        !sulfur_graphics_environment_settings_valid(settings)) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (settings == NULL || !settings->background_visible) return SULFUR_STATUS_SUCCESS;
    if (environment->background_only && settings->background_map != SULFUR_ENVIRONMENT_BACKGROUND_RADIANCE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_mat4f inverse_view, inverse_projection;
    sulfur_status status = sulfur_mat4f_inverse(view, &inverse_view);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_mat4f_inverse(projection, &inverse_projection);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const bool orthographic = projection.m[12] == 0.f && projection.m[13] == 0.f &&
        projection.m[14] == 0.f && projection.m[15] != 0.f;
    sulfur_mat4f rays = {0};
    for (size_t row = 0U; row < 3U; ++row) {
        inverse_view.m[4U * row + 3U] = 0.f;
        if (orthographic) rays.m[4U * row + 3U] = -inverse_view.m[4U * row + 2U];
    }
    if (!orthographic) rays = sulfur_transform_compose_f32(inverse_view, inverse_projection);
    sulfur_graphics_geometry *quad = sulfur_graphics_environment_quad(target->context);
    if (quad == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_graphics_material material = {.shading = SULFUR_GRAPHICS_SHADING_LAMBERT,
        .diffuse = {1,1,1}, .opacity = 1.f};
    const bool hdr = target->format == VK_FORMAT_R32G32B32A32_SFLOAT;
    return graphics_draw_material_range(target, quad, &material, NULL, hdr ? 0.f : exposure_ev,
        hdr ? SULFUR_GRAPHICS_TONE_MAP_NONE : tone_map, NULL, environment, settings, &rays, NULL, NULL, 0U,
        identity, identity, identity, (sulfur_graphics_depth_state){0}, SULFUR_GRAPHICS_TRIANGLES, 0U, 6U);
}

sulfur_status sulfur_graphics_draw_spatial_lit(sulfur_graphics_target *target,
    sulfur_graphics_geometry *geometry, const sulfur_graphics_lit_material *material,
    const sulfur_graphics_lighting *lighting, sulfur_mat4f model, sulfur_mat4f view,
    sulfur_mat4f projection, sulfur_graphics_depth_state depth)
{
    if (geometry == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_graphics_draw_lit_range(target, geometry, material, lighting, model, view, projection,
        depth, geometry->topology, 0U, geometry->index_count);
}

sulfur_status sulfur_graphics_draw_spatial_material_lights(sulfur_graphics_target *target,
    sulfur_graphics_geometry *geometry, const sulfur_graphics_material *material,
    const sulfur_graphics_light *lights, size_t light_count, sulfur_mat4f model,
    sulfur_mat4f view, sulfur_mat4f projection, sulfur_graphics_depth_state depth)
{
    if (geometry == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_graphics_draw_material_range(target, geometry, material, lights, light_count,
        model, view, projection, depth, geometry->topology, 0, geometry->index_count);
}

sulfur_status sulfur_graphics_draw_spatial_material(sulfur_graphics_target *target,
    sulfur_graphics_geometry *geometry, const sulfur_graphics_material *material,
    const sulfur_graphics_directional_light *light, sulfur_mat4f model,
    sulfur_mat4f view, sulfur_mat4f projection, sulfur_graphics_depth_state depth)
{
    sulfur_graphics_light lights[2] = {0};
    size_t count = 0;
    if (material != NULL && (material->shading == SULFUR_GRAPHICS_SHADING_TRADITIONAL ||
        material->shading == SULFUR_GRAPHICS_SHADING_LAMBERT) &&
        light != NULL && light->enabled) {
        if (!graphics_unit_interval(light->ambient_intensity) ||
            !graphics_unit_interval(light->diffuse_intensity)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        lights[count++] = (sulfur_graphics_light){.type = SULFUR_GRAPHICS_LIGHT_AMBIENT,
            .enabled = true, .color = light->color, .intensity = light->ambient_intensity};
        lights[count++] = (sulfur_graphics_light){.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL,
            .enabled = true, .color = light->color, .intensity = light->diffuse_intensity,
            .direction = light->direction};
    }
    return sulfur_graphics_draw_spatial_material_lights(target, geometry, material, lights, count,
        model, view, projection, depth);
}

static sulfur_status graphics_draw_masked(
    sulfur_graphics_target *target, float x, float y, float width, float height,
    sulfur_graphics_texture *source, sulfur_graphics_filter source_filter,
    sulfur_graphics_texture *mask, sulfur_graphics_filter mask_filter,
    sulfur_graphics_mask_mode mask_mode, float opacity, bool visualize_depth)
{
    if (target == NULL || !target->frame_active || !isfinite(x) || !isfinite(y) ||
        !isfinite(width) || !isfinite(height) || !isfinite(opacity) ||
        width <= 0.0f || height <= 0.0f || source == NULL || source->shadow != visualize_depth ||
        (mask != NULL && mask->shadow) ||
        (source_filter != SULFUR_GRAPHICS_FILTER_NEAREST &&
         source_filter != SULFUR_GRAPHICS_FILTER_LINEAR) ||
        (mask != NULL && mask_filter != SULFUR_GRAPHICS_FILTER_NEAREST &&
         mask_filter != SULFUR_GRAPHICS_FILTER_LINEAR) ||
        (mask_mode != SULFUR_GRAPHICS_MASK_ALPHA &&
         mask_mode != SULFUR_GRAPHICS_MASK_LUMINANCE)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status st = graphics_validate_composite_tex(target, source);
    if (st == SULFUR_STATUS_SUCCESS && mask != NULL) {
        st = graphics_validate_composite_tex(target, mask);
    }
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }
    if (target->width == 0U || target->height == 0U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }

    sulfur_vec3f p0 = {0}, p1 = {0};
    st = sulfur_transform_point_f32(target->mapping, (sulfur_vec3f){x, y, 0.0f}, &p0);
    if (st == SULFUR_STATUS_SUCCESS) {
        st = sulfur_transform_point_f32(
            target->mapping, (sulfur_vec3f){x + width, y + height, 0.0f}, &p1);
    }
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }
    float scale = (float)target->scale;
    float rx = (fminf(p0.x, p1.x) + target->pane_origin[0]) * scale;
    float ry = (fminf(p0.y, p1.y) + target->pane_origin[1]) * scale;
    float rw = fabsf(p1.x - p0.x) * scale;
    float rh = fabsf(p1.y - p0.y) * scale;
    if (!isfinite(rx) || !isfinite(ry) || !isfinite(rw) || !isfinite(rh)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }

    st = graphics_reserve((void **)&target->draws, &target->draw_capacity,
                          target->draw_count + 1U, sizeof(*target->draws));
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }
    sulfur_graphics_texture *tex2 = mask != NULL ? mask : source;
    uint32_t flags = (source->premultiplied ? 2U : 0U) |
                     (tex2->premultiplied ? 4U : 0U) |
                     (mask != NULL ? 16U : 0U);
    struct sulfur_graphics_draw *draw = &target->draws[target->draw_count++];
    *draw = (struct sulfur_graphics_draw){
        .texture = source,
        .texture2 = tex2,
        .filter = source_filter,
        .filter2 = mask != NULL ? mask_filter : source_filter,
        .primitive_end = (uint32_t)target->primitive_count,
        .composite_mode = visualize_depth ? 6U : (mask_mode == SULFUR_GRAPHICS_MASK_LUMINANCE ? 1U : 0U) + 1U,
        .aux_offset = 0U,
        .clip_head = target->clip_path_head,
        .composite_flags = flags,
        .composite_rect = {rx, ry, rw, rh},
        .composite_extra = {opacity, 0.0f, 0.0f, 0.0f},
        .composite_replace = false,
    };
    memcpy(draw->clip, target->clip, sizeof(draw->clip));
    ++source->frame_references;
    ++tex2->frame_references;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_draw_masked(sulfur_graphics_target *target, float x, float y, float width, float height,
    sulfur_graphics_texture *source, sulfur_graphics_filter source_filter,
    sulfur_graphics_texture *mask, sulfur_graphics_filter mask_filter, sulfur_graphics_mask_mode mask_mode, float opacity)
{
    return graphics_draw_masked(target, x, y, width, height, source, source_filter, mask, mask_filter, mask_mode, opacity, false);
}

sulfur_status sulfur_graphics_draw_shadow_atlas(sulfur_graphics_target *target,
    float x, float y, float width, float height, sulfur_graphics_texture *atlas)
{
    return graphics_draw_masked(target, x, y, width, height, atlas, SULFUR_GRAPHICS_FILTER_NEAREST,
        NULL, SULFUR_GRAPHICS_FILTER_NEAREST, SULFUR_GRAPHICS_MASK_ALPHA, 1.f, true);
}

sulfur_status sulfur_graphics_draw_tone_mapped(sulfur_graphics_target *target,
    float x, float y, float width, float height, sulfur_graphics_texture *source,
    sulfur_graphics_filter filter, float exposure_ev, sulfur_graphics_tone_map tone_map)
{
    if (source == NULL || !source->hdr || !graphics_output_valid(exposure_ev, tone_map)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_graphics_draw_masked(target, x, y, width, height, source, filter,
        NULL, filter, SULFUR_GRAPHICS_MASK_ALPHA, 1.f);
    if (status == SULFUR_STATUS_SUCCESS) {
        struct sulfur_graphics_draw *draw = &target->draws[target->draw_count - 1U];
        draw->composite_mode = 5U;
        draw->composite_extra[1] = exposure_ev;
        draw->composite_extra[2] = (float)tone_map;
    }
    return status;
}

sulfur_status sulfur_graphics_draw_pattern_masked(
    sulfur_graphics_target *target, float x, float y, float width, float height,
    sulfur_graphics_texture *tile, sulfur_graphics_filter tile_filter,
    sulfur_mat3d tile_to_geometry, float tile_width, float tile_height,
    sulfur_graphics_texture *mask, float opacity)
{
    if (target == NULL || !target->frame_active || !isfinite(x) || !isfinite(y) ||
        !isfinite(width) || !isfinite(height) || !isfinite(opacity) ||
        !isfinite(tile_width) || !isfinite(tile_height) ||
        width <= 0.0f || height <= 0.0f || tile_width <= 0.0f || tile_height <= 0.0f ||
        (tile_filter != SULFUR_GRAPHICS_FILTER_NEAREST &&
         tile_filter != SULFUR_GRAPHICS_FILTER_LINEAR)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if ((tile != NULL && tile->shadow) || (mask != NULL && mask->shadow)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status st = graphics_validate_composite_tex(target, tile);
    if (st == SULFUR_STATUS_SUCCESS && mask != NULL) {
        st = graphics_validate_composite_tex(target, mask);
    }
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }

    sulfur_mat3d uv_to_tile = sulfur_transform_2d_scale_f64(
        (double)tile_width, (double)tile_height);
    sulfur_mat3d geom_to_pane = sulfur_transform_2d_matrix_f64(
        target->mapping.m[0], target->mapping.m[4],
        target->mapping.m[1], target->mapping.m[5],
        target->mapping.m[3], target->mapping.m[7]);
    sulfur_mat3d pane_to_fb = sulfur_mat3d_multiply(
        sulfur_transform_2d_scale_f64((double)target->scale, (double)target->scale),
        sulfur_transform_2d_translation_f64(target->pane_origin[0], target->pane_origin[1]));
    sulfur_mat3d uv_to_fb = sulfur_mat3d_multiply(
        pane_to_fb, sulfur_mat3d_multiply(geom_to_pane,
                                     sulfur_mat3d_multiply(tile_to_geometry, uv_to_tile)));
    sulfur_mat3d fb_to_uv;
    if (sulfur_mat3d_inverse(uv_to_fb, &fb_to_uv) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_SUCCESS;
    }

    sulfur_vec3f p0 = {0}, p1 = {0};
    st = sulfur_transform_point_f32(target->mapping, (sulfur_vec3f){x, y, 0.0f}, &p0);
    if (st == SULFUR_STATUS_SUCCESS) {
        st = sulfur_transform_point_f32(
            target->mapping, (sulfur_vec3f){x + width, y + height, 0.0f}, &p1);
    }
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }
    float scale = (float)target->scale;
    float rx = (fminf(p0.x, p1.x) + target->pane_origin[0]) * scale;
    float ry = (fminf(p0.y, p1.y) + target->pane_origin[1]) * scale;
    float rw = fabsf(p1.x - p0.x) * scale;
    float rh = fabsf(p1.y - p0.y) * scale;

    size_t aux_base = target->aux_count;
    st = graphics_add_aux(target, (struct sulfur_graphics_aux_vec4){{
        (float)fb_to_uv.m[0], (float)fb_to_uv.m[1], (float)fb_to_uv.m[2], 0.0f}},
        SULFUR_AUX_TAG_PATTERN_ROW);
    if (st == SULFUR_STATUS_SUCCESS) {
        st = graphics_add_aux(target, (struct sulfur_graphics_aux_vec4){{
            (float)fb_to_uv.m[3], (float)fb_to_uv.m[4], (float)fb_to_uv.m[5], 0.0f}},
            SULFUR_AUX_TAG_PATTERN_ROW);
    }
    if (st == SULFUR_STATUS_SUCCESS) {
        st = graphics_reserve((void **)&target->draws, &target->draw_capacity,
                              target->draw_count + 1U, sizeof(*target->draws));
    }
    if (st != SULFUR_STATUS_SUCCESS) {
        target->aux_count = aux_base;
        return st;
    }

    sulfur_graphics_texture *tex2 = mask != NULL ? mask : tile;
    uint32_t flags = (tile->premultiplied ? 2U : 0U) |
                     (tex2->premultiplied ? 4U : 0U) |
                     (mask != NULL ? 16U : 0U);
    struct sulfur_graphics_draw *draw = &target->draws[target->draw_count++];
    *draw = (struct sulfur_graphics_draw){
        .texture = tile,
        .texture2 = tex2,
        .filter = tile_filter,
        .filter2 = SULFUR_GRAPHICS_FILTER_LINEAR,
        .primitive_end = (uint32_t)target->primitive_count,
        .composite_mode = 3U,
        .aux_offset = (uint32_t)aux_base,
        .clip_head = target->clip_path_head,
        .composite_flags = flags,
        .composite_rect = {rx, ry, rw, rh},
        .composite_extra = {opacity, 0.0f, 0.0f, 0.0f},
        .composite_replace = false,
    };
    memcpy(draw->clip, target->clip, sizeof(draw->clip));
    ++tile->frame_references;
    ++tex2->frame_references;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_apply_filter(
    sulfur_graphics_target *target, const sulfur_graphics_filter_description *desc)
{
    if (target == NULL || !target->frame_active || desc == NULL ||
        desc->in1 == NULL ||
        desc->op < SULFUR_GRAPHICS_FILTER_FLOOD ||
        desc->op > SULFUR_GRAPHICS_FILTER_LIGHTING ||
        (desc->param_count > 0U && desc->params == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    static const size_t minimum_params[] = {
        [SULFUR_GRAPHICS_FILTER_COLOR_MATRIX] = 20U,
        [SULFUR_GRAPHICS_FILTER_COMPONENT_TRANSFER] = 1024U,
        [SULFUR_GRAPHICS_FILTER_COMPOSITE] = 1U,
        [SULFUR_GRAPHICS_FILTER_CONVOLVE_MATRIX] = 8U,
        [SULFUR_GRAPHICS_FILTER_LIGHTING] = 16U,
    };
    size_t required = minimum_params[desc->op];
    for (size_t i = 0U; i < 4U; ++i) {
        if (!isfinite(desc->subregion[i]) || !isfinite(desc->scalar_params[i])) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (desc->param_count < required || desc->param_count > 1032U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    for (size_t i = 0U; i < desc->param_count; ++i) {
        if (!isfinite(desc->params[i])) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (desc->op == SULFUR_GRAPHICS_FILTER_GAUSSIAN_BLUR_H ||
        desc->op == SULFUR_GRAPHICS_FILTER_GAUSSIAN_BLUR_V) {
        float radius = desc->scalar_params[0];
        if (radius < 0.0f || radius > 256.0f || truncf(radius) != radius ||
            desc->param_count < 2U * (size_t)radius + 1U) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    } else if (desc->op == SULFUR_GRAPHICS_FILTER_CONVOLVE_MATRIX) {
        float columns = desc->params[0];
        float rows = desc->params[1];
        if (columns < 1.0f || rows < 1.0f || columns > 32.0f || rows > 32.0f ||
            truncf(columns) != columns || truncf(rows) != rows ||
            desc->params[2] < 0.0f || desc->params[2] >= columns ||
            desc->params[3] < 0.0f || desc->params[3] >= rows ||
            desc->params[4] == 0.0f ||
            desc->param_count < 8U + (size_t)columns * (size_t)rows) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    } else if (desc->op == SULFUR_GRAPHICS_FILTER_MORPHOLOGY &&
               (desc->scalar_params[0] < 0.0f || desc->scalar_params[0] > 64.0f ||
                desc->scalar_params[1] < 0.0f || desc->scalar_params[1] > 64.0f)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if ((desc->in1 != NULL && desc->in1->shadow) || (desc->in2 != NULL && desc->in2->shadow)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status st = graphics_validate_composite_tex(target, desc->in1);
    sulfur_graphics_texture *tex2 = desc->in2 != NULL ? desc->in2 : desc->in1;
    if (st == SULFUR_STATUS_SUCCESS && desc->in2 != NULL) {
        st = graphics_validate_composite_tex(target, desc->in2);
    }
    if (st != SULFUR_STATUS_SUCCESS) {
        return st;
    }

    size_t aux_base = target->aux_count;
    size_t vec4_count = (desc->param_count + 3U) / 4U;
    for (size_t i = 0U; i < vec4_count && st == SULFUR_STATUS_SUCCESS; ++i) {
        struct sulfur_graphics_aux_vec4 v = {0};
        for (size_t j = 0U; j < 4U && i * 4U + j < desc->param_count; ++j) {
            v.v[j] = desc->params[i * 4U + j];
        }
        st = graphics_add_aux(target, v, SULFUR_AUX_TAG_PLAIN);
    }
    if (st == SULFUR_STATUS_SUCCESS) {
        st = graphics_reserve((void **)&target->draws, &target->draw_capacity,
                              target->draw_count + 1U, sizeof(*target->draws));
    }
    if (st != SULFUR_STATUS_SUCCESS) {
        target->aux_count = aux_base;
        return st;
    }

    uint32_t flags = (desc->in1->premultiplied ? 2U : 0U) |
                     (tex2->premultiplied ? 4U : 0U) |
                     (desc->linear_color_space ? 8U : 0U);
    float scale = (float)target->scale;
    struct sulfur_graphics_draw *draw = &target->draws[target->draw_count++];
    *draw = (struct sulfur_graphics_draw){
        .texture = desc->in1,
        .texture2 = tex2,
        .filter = desc->sampler_filter,
        .filter2 = desc->sampler_filter,
        .primitive_end = (uint32_t)target->primitive_count,
        .composite_mode = 11U + (uint32_t)desc->op,
        .aux_offset = (uint32_t)aux_base,
        .clip_head = 0U,
        .composite_flags = flags,
        .composite_rect = {
            (desc->subregion[0] + target->pane_origin[0]) * scale,
            (desc->subregion[1] + target->pane_origin[1]) * scale,
            desc->subregion[2] * scale,
            desc->subregion[3] * scale,
        },
        .composite_extra = {
            desc->scalar_params[0], desc->scalar_params[1],
            desc->scalar_params[2], desc->scalar_params[3],
        },
        .composite_replace = true,
    };
    memcpy(draw->clip, target->clip, sizeof(draw->clip));
    ++desc->in1->frame_references;
    ++tex2->frame_references;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status graphics_buffer(sulfur_graphics_target *target, sulfur_buffer **buffer,
                                     uint64_t needed)
{
    if (*buffer != NULL && (*buffer)->size >= needed) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_buffer_destroy(*buffer);
    *buffer = NULL;
    uint64_t size = 256U;
    while (size < needed) {
        if (size > UINT64_MAX / 2U) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        size *= 2U;
    }
    sulfur_buffer_description desc = {
        .size = size,
        .usage = SULFUR_BUFFER_STORAGE,
        .preference = SULFUR_MEMORY_HOST,
        .required = {.host_visible = true},
        .preferred = {.host_coherent = true},
    };
    return sulfur_buffer_create_budgeted(target->context->device, &desc, target->budget,
                                          buffer);
}

static void graphics_record_primitives(sulfur_graphics_target *target,
                                       uint32_t start, uint32_t end, uint32_t srgb)
{
    if (start == end) {
        return;
    }
    vkCmdBindPipeline(target->command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      target->pipeline);
    vkCmdBindDescriptorSets(target->command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            target->pipeline_layout, 0U, 1U, &target->descriptor_set,
                            0U, NULL);
    const struct {
        uint32_t encoding, padding[2];
        float scale, center[2];
    } push = {
        .encoding = srgb,
        .padding = {target->transmission_padding[0], target->transmission_padding[1]},
        .scale = target->transmission_projection_scale > 0.f ? target->transmission_projection_scale : 1.f,
        .center = {
            .5f * target->extent.width - target->transmission_padding[0],
            .5f * target->extent.height - target->transmission_padding[1],
        },
    };
    vkCmdPushConstants(target->command_buffer, target->pipeline_layout,
                       VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0U, sizeof(push), &push);
    vkCmdDraw(target->command_buffer, 6U * (end - start), 1U, 6U * start, 0U);
}

static enum sulfur_graphics_geometry_pipeline geometry_pipeline(const struct sulfur_graphics_draw *draw)
{
    if (draw->shadow_depth) {
        return draw->use_material ? SULFUR_GRAPHICS_PIPELINE_SHADOW : SULFUR_GRAPHICS_PIPELINE_SHADOW_OPAQUE;
    }
    if (draw->material_layout == GRAPHICS_MATERIAL_PACKED) {
        return draw->environment != NULL ? SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_PACKED :
            SULFUR_GRAPHICS_PIPELINE_PBR_PACKED;
    }
    if (draw->material_layout == GRAPHICS_MATERIAL_FULL) {
        return draw->environment != NULL ? SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_OPTICAL_MAPS :
            SULFUR_GRAPHICS_PIPELINE_PBR_OPTICAL_MAPS;
    }
    if (draw->material_layout == GRAPHICS_MATERIAL_LAYERS) {
        return draw->environment != NULL ? SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_TEXTURE_LAYERS :
            SULFUR_GRAPHICS_PIPELINE_PBR_TEXTURE_LAYERS;
    }
    if (draw->material_layout == GRAPHICS_MATERIAL_OPTICAL) {
        return draw->environment != NULL ? SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_OPTICAL_COMPACT :
            SULFUR_GRAPHICS_PIPELINE_PBR_OPTICAL_COMPACT;
    }
    if (draw->material_layout == GRAPHICS_MATERIAL_OPTICAL_MINIMAL) {
        return SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR_OPTICAL_MINIMAL;
    }
    if (draw->environment != NULL) {
        return draw->material_shading == SULFUR_GRAPHICS_SHADING_PBR ? SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_PBR :
            SULFUR_GRAPHICS_PIPELINE_ENVIRONMENT_TRADITIONAL;
    }
    if (draw->material_shading == SULFUR_GRAPHICS_SHADING_PBR) {
        return draw->basic_material ? SULFUR_GRAPHICS_PIPELINE_SPATIAL_LIGHTING_BASIC :
            SULFUR_GRAPHICS_PIPELINE_SPATIAL_LIGHTING;
    }
    if (draw->use_material) {
        return draw->material_shading == SULFUR_GRAPHICS_SHADING_TRADITIONAL ||
            draw->material_shading == SULFUR_GRAPHICS_SHADING_LAMBERT
            ? (draw->basic_material ? SULFUR_GRAPHICS_PIPELINE_MATERIAL_TRADITIONAL_BASIC :
                SULFUR_GRAPHICS_PIPELINE_MATERIAL_TRADITIONAL) : SULFUR_GRAPHICS_PIPELINE_MATERIAL_UNLIT;
    }
    if (draw->visualize_normals) {
        return SULFUR_GRAPHICS_PIPELINE_NORMAL;
    }
    return draw->texture != NULL ? SULFUR_GRAPHICS_PIPELINE_TEXTURE : SULFUR_GRAPHICS_PIPELINE_UNLIT;
}

static void graphics_issue_geometry(sulfur_graphics_target *target, const struct sulfur_graphics_draw *draw)
{
    sulfur_graphics_geometry *geometry = draw->geometry;
    const uint32_t count = draw->instance_count != 0 ? draw->instance_count : 1;
    if (geometry->indices != NULL) {
        vkCmdBindIndexBuffer(target->command_buffer, geometry->indices->handle,
                             geometry->index_offset, VK_INDEX_TYPE_UINT32);
        if (geometry->indirect != NULL) {
            vkCmdDrawIndexedIndirect(target->command_buffer, geometry->indirect->handle, geometry->indirect_offset,
                1U, sizeof(VkDrawIndexedIndirectCommand));
        } else {
            vkCmdDrawIndexed(target->command_buffer, draw->index_count, count, draw->first_index, 0, 0U);
        }
    } else if (geometry->indirect != NULL) {
        vkCmdDrawIndirect(target->command_buffer, geometry->indirect->handle, geometry->indirect_offset,
            1U, sizeof(VkDrawIndirectCommand));
    } else {
        vkCmdDraw(target->command_buffer, geometry->vertex_count,
                   count, 0U, 0U);
    }
}

static void graphics_record_geometry(sulfur_graphics_target *target,
                                     const struct sulfur_graphics_draw *draw,
                                     uint32_t srgb)
{
    sulfur_graphics_geometry *geometry = draw->geometry;
    enum sulfur_graphics_geometry_pipeline kind = geometry_pipeline(draw);
    vkCmdBindPipeline(target->command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      target->geometry_pipelines[kind][draw->topology][draw->pipeline_state][geometry->has_normals]);
    if (draw->topology == SULFUR_GRAPHICS_LINES || draw->topology == SULFUR_GRAPHICS_LINE_STRIP) {
        const sulfur_device *device = target->context->device;
        const float width = draw->line_width > 0 && device->wide_lines ?
            fminf(device->line_width_range[1],fmaxf(device->line_width_range[0],draw->line_width)) : 1.0f;
        vkCmdSetLineWidth(target->command_buffer,width);
    }
    VkPipelineLayout layout = target->geometry_pipeline_layouts[kind];
    if (draw->texture != NULL) {
        VkDescriptorSet descriptor = draw->texture->descriptor_sets[draw->filter];
        vkCmdBindDescriptorSets(target->command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                layout, 0U, 1U, &descriptor, 0U, NULL);
    }
    const VkBuffer buffers[] = {geometry->vertices->handle,
        geometry->fog_depths != NULL ? geometry->fog_depths->handle : geometry->vertices->handle};
    const VkDeviceSize offsets[] = {geometry->vertex_offset, 0U};
    vkCmdBindVertexBuffers(target->command_buffer,0U,draw->use_material && !draw->shadow_depth ? 2U : 1U,
        buffers,offsets);
    if (draw->use_material || draw->shadow_depth) {
        const sulfur_device *device = target->context->device;
        struct graphics_material_push push = {
            .transform = sulfur_mat4f_transpose(draw->transform),
            .base = draw->aux_offset,
            .srgb_attachment = srgb,
            .instance_data_offset = draw->instance_data_offset,
            .packed_material_offset = draw->aux_offset + draw->packed_material_offset,
            .optical_order_key = target->optical_order_key,
            .optical_order_index = target->optical_order_index,
            .point_size = draw->topology == SULFUR_GRAPHICS_POINTS && device->large_points ?
                fminf(device->point_size_range[1],fmaxf(device->point_size_range[0],4.f)) : 1.f,
        };
        memcpy(push.clip, draw->clip, sizeof(push.clip));
        if (draw->transmission) {
            const sulfur_graphics_target *capture = target;
            const uint32_t *padding = capture->transmission_padding;
            const float scale = capture->transmission_projection_scale > 0.f ? capture->transmission_projection_scale : 1.f;
            push.transmission_transform[2] = (float)(capture->extent.width - 2U * padding[0]) / capture->extent.width * scale;
            push.transmission_transform[3] = (float)(capture->extent.height - 2U * padding[1]) / capture->extent.height * scale;
            push.transmission_encoding = 2U;
        } else if (draw->soft) {
            memcpy(push.transmission_transform, draw->soft_projection, sizeof(push.transmission_transform));
            memcpy(&push.transmission_encoding, &draw->soft_offset, sizeof(push.transmission_encoding));
            if (push.transmission_encoding == 2U) {
                push.transmission_encoding = 0U;
            }
        }
        if (draw->use_material) {
            vkCmdBindDescriptorSets(target->command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    layout, 0U, 1U, &draw->material_set, 0U, NULL);
            if (draw->environment != NULL) {
                vkCmdBindDescriptorSets(target->command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                    layout, 1U, 1U, &draw->environment->set, 0U, NULL);
            }
        }
        vkCmdPushConstants(target->command_buffer, layout, VK_SHADER_STAGE_VERTEX_BIT |
            VK_SHADER_STAGE_FRAGMENT_BIT, 0U, sizeof(push), &push);
    } else if (kind == SULFUR_GRAPHICS_PIPELINE_NORMAL) {
        struct graphics_normal_push push = {
            .transform = sulfur_mat4f_transpose(draw->transform),
        };
        for (size_t row = 0U; row < 3U; ++row) {
            memcpy(push.normal_rows[row], draw->normal_matrix.m + row * 3U, 3U * sizeof(float));
        }
        push.normal_rows[0][3] = (float)srgb;
        memcpy(push.clip, draw->clip, sizeof(push.clip));
        vkCmdPushConstants(target->command_buffer, layout,
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0U, sizeof(push), &push);
    } else {
        struct {
            float color[4];
            float clip[4];
            sulfur_mat4f transform;
            uint32_t srgb;
            uint32_t premultiplied;
            uint32_t padding[2];
            float region[4];
        } push = {
            .color = {draw->color.red, draw->color.green,
                      draw->color.blue, draw->color.alpha},
            .srgb = srgb,
            .premultiplied = draw->texture == NULL ? 0U : draw->texture->premultiplied ? 1U :
                draw->filter == SULFUR_GRAPHICS_FILTER_LINEAR ? 2U : 0U,
        };
        memcpy(push.clip, draw->clip, sizeof(push.clip));
        push.transform = sulfur_mat4f_transpose(draw->transform);
        if (draw->texture != NULL) {
            push.region[0] = (float)draw->region.x / (float)draw->texture->width;
            push.region[1] = (float)draw->region.y / (float)draw->texture->height;
            push.region[2] = (float)draw->region.width / (float)draw->texture->width;
            push.region[3] = (float)draw->region.height / (float)draw->texture->height;
        }
        vkCmdPushConstants(target->command_buffer, layout,
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
            0U, draw->texture != NULL ? sizeof(push) : 25U * sizeof(uint32_t), &push);
    }
    graphics_issue_geometry(target, draw);
}

static bool graphics_draw_scissor(sulfur_graphics_target *target, const struct sulfur_graphics_draw *draw,
    VkRect2D pane_scissor, VkRect2D *scissor)
{
    float left = fmaxf((float)pane_scissor.offset.x, draw->clip[0]);
    float top = fmaxf((float)pane_scissor.offset.y, draw->clip[1]);
    float right = fminf((float)(pane_scissor.offset.x +
                         (int64_t)pane_scissor.extent.width), draw->clip[2]);
    float bottom = fminf((float)(pane_scissor.offset.y +
                          (int64_t)pane_scissor.extent.height), draw->clip[3]);
    left = fmaxf(0.0f, fminf(left, (float)target->extent.width));
    top = fmaxf(0.0f, fminf(top, (float)target->extent.height));
    right = fmaxf(left, fminf(right, (float)target->extent.width));
    bottom = fmaxf(top, fminf(bottom, (float)target->extent.height));
    int32_t x0 = (int32_t)ceilf(left);
    int32_t y0 = (int32_t)ceilf(top);
    int32_t x1 = (int32_t)floorf(right);
    int32_t y1 = (int32_t)floorf(bottom);
    if (x1 <= x0 || y1 <= y0 ||
        pane_scissor.extent.width == 0U || pane_scissor.extent.height == 0U) {
        return false;
    }
    *scissor = (VkRect2D){{x0, y0}, {(uint32_t)(x1 - x0), (uint32_t)(y1 - y0)}};
    return true;
}

static void graphics_record_shader(sulfur_graphics_target *target, const struct sulfur_graphics_draw *draw,
    VkRect2D pane_scissor, uint32_t srgb)
{
    VkRect2D scissor;
    if (!graphics_draw_scissor(target, draw, pane_scissor, &scissor)) {
        return;
    }
    struct graphics_shader_pipeline *pipeline = graphics_shader_find_pipeline(target, draw);
    VkCommandBuffer command = target->command_buffer;
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->handle);
    vkCmdSetScissor(command, 0U, 1U, &scissor);
    struct graphics_shader_push push = {
        .transform = sulfur_mat4f_transpose(draw->transform),
        .color = {draw->color.red, draw->color.green, draw->color.blue, draw->color.alpha},
        .metadata = {srgb, 0U, draw->shader->texture_count, 0U},
    };
    memcpy(push.viewport, draw->composite_rect, sizeof(push.viewport));
    memcpy(push.parameters, draw->shader_inputs.parameters, sizeof(push.parameters));
    VkDescriptorSet sets[SULFUR_GRAPHICS_SHADER_TEXTURES];
    for (uint32_t i = 0U; i < draw->shader->texture_count; ++i) {
        const sulfur_graphics_material_map map = draw->shader_inputs.textures[i];
        sets[i] = map.texture->descriptor_sets[map.filter];
        if (map.texture->premultiplied) {
            push.metadata[1] |= 1U << i;
        }
    }
    if (draw->shader->texture_count != 0U) {
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, draw->shader->layout,
            0U, draw->shader->texture_count, sets, 0U, NULL);
    }
    if (draw->shader->buffer_set != VK_NULL_HANDLE) {
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, draw->shader->layout,
            draw->shader->texture_count, 1U, &draw->shader->buffer_set, 0U, NULL);
    }
    vkCmdPushConstants(command, draw->shader->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
        0U, sizeof(push), &push);
    if (draw->geometry != NULL) {
        if (draw->topology == SULFUR_GRAPHICS_LINES || draw->topology == SULFUR_GRAPHICS_LINE_STRIP) {
            const sulfur_device *device = target->context->device;
            float width = draw->line_width > 0 && device->wide_lines ? fminf(device->line_width_range[1],
                fmaxf(device->line_width_range[0], draw->line_width)) : 1.0f;
            vkCmdSetLineWidth(command, width);
        }
        const VkDeviceSize offset = draw->geometry->vertex_offset;
        vkCmdBindVertexBuffers(command, 0U, 1U, &draw->geometry->vertices->handle, &offset);
        graphics_issue_geometry(target, draw);
    } else {
        vkCmdDraw(command, 3U, 1U, 0U, 0U);
    }
    vkCmdSetScissor(command, 0U, 1U, &pane_scissor);
}

static void graphics_record_native(sulfur_graphics_target *target,
                                   const struct sulfur_graphics_draw *draw,
                                   VkRect2D pane_scissor)
{
    VkRect2D scissor;
    if (!graphics_draw_scissor(target, draw, pane_scissor, &scissor)) {
        return;
    }
    sulfur_graphics_recording recording = {
        .command_buffer = target->command_buffer,
        .render_pass = target->render_pass,
        .color_format = target->format,
        .depth_format = target->depth_format,
        .extent = target->extent,
        .viewport = {
            .x = (float)pane_scissor.offset.x,
            .y = (float)pane_scissor.offset.y,
            .width = (float)pane_scissor.extent.width,
            .height = (float)pane_scissor.extent.height,
            .minDepth = 0.0f, .maxDepth = 1.0f,
        },
        .scissor = scissor,
    };
    vkCmdSetViewport(target->command_buffer, 0U, 1U, &recording.viewport);
    vkCmdSetScissor(target->command_buffer, 0U, 1U, &recording.scissor);
    draw->native_record(&recording, draw->native_user);
    const VkViewport viewport = {
        .x = 0.0f, .y = 0.0f,
        .width = (float)target->extent.width,
        .height = (float)target->extent.height,
        .minDepth = 0.0f, .maxDepth = 1.0f,
    };
    vkCmdSetViewport(target->command_buffer, 0U, 1U, &viewport);
    vkCmdSetScissor(target->command_buffer, 0U, 1U, &pane_scissor);
}

static void graphics_record_composite(sulfur_graphics_target *target,
                                      const struct sulfur_graphics_draw *draw,
                                      uint32_t srgb)
{
    VkPipeline pipe = draw->composite_replace ? target->composite_replace_pipeline
                                              : target->composite_blend_pipeline;
    vkCmdBindPipeline(target->command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    VkDescriptorSet sets[3] = {
        target->descriptor_set,
        draw->texture->descriptor_sets[draw->filter],
        draw->texture2->descriptor_sets[draw->filter2],
    };
    vkCmdBindDescriptorSets(target->command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            target->composite_pipeline_layout, 0U, 3U, sets, 0U, NULL);
    struct {
        float clip[4];
        float rect[4];
        uint32_t mode;
        uint32_t aux_offset;
        uint32_t clip_head;
        uint32_t flags;
        float extra[4];
        uint32_t capture_padding[2];
        float capture_scale, capture_center[2];
    } push = {
        .capture_padding = {target->transmission_padding[0], target->transmission_padding[1]},
        .capture_scale = target->transmission_projection_scale > 0.f ? target->transmission_projection_scale : 1.f,
        .capture_center = {
            .5f * target->extent.width - target->transmission_padding[0],
            .5f * target->extent.height - target->transmission_padding[1],
        },
        .mode = draw->composite_mode - 1U,
        .aux_offset = draw->aux_offset,
        .clip_head = draw->clip_head,
        .flags = draw->composite_flags | (srgb != 0U ? 1U : 0U) | (srgb == 2U ? 32U : 0U),
    };
    memcpy(push.clip, draw->clip, sizeof(push.clip));
    memcpy(push.rect, draw->composite_rect, sizeof(push.rect));
    memcpy(push.extra, draw->composite_extra, sizeof(push.extra));
    vkCmdPushConstants(target->command_buffer, target->composite_pipeline_layout,
                       VK_SHADER_STAGE_FRAGMENT_BIT, 0U, sizeof(push), &push);
    vkCmdDraw(target->command_buffer, 3U, 1U, 0U, 0U);
}

static void graphics_capture_transmission(sulfur_graphics_target *target)
{
    VkCommandBuffer command = target->command_buffer;
    const VkImageLayout color_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    const VkImage source = target->offscreen_texture->image;
    const VkImage destination = target->transmission_image->image;
    VkImageMemoryBarrier barriers[] = {
        {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
         .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
         .oldLayout = color_layout, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
         .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
         .image = source, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U}},
        {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
         .srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
         .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
         .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
         .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
         .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
         .image = destination, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U}},
    };
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0U, 0U, NULL, 0U, NULL, 2U, barriers);
    const VkImageCopy copy = {
        .srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 0U, 1U},
        .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 0U, 1U},
        .extent = {target->extent.width, target->extent.height, 1U},
    };
    vkCmdCopyImage(command, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        destination, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1U, &copy);
    barriers[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barriers[0].newLayout = color_layout;
    barriers[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barriers[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    barriers[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barriers[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barriers[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barriers[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        0U, 0U, NULL, 0U, NULL, 2U, barriers);
}

static void graphics_begin_transmission_pass(sulfur_graphics_target *target, bool resume)
{
    VkCommandBuffer command = target->command_buffer;
    const VkMemoryBarrier depth = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
    };
    const VkPipelineStageFlags depth_stages = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    if (resume) {
        vkCmdPipelineBarrier(command, depth_stages, depth_stages, 0U, 1U, &depth, 0U, NULL, 0U, NULL);
    }
    const VkClearValue clear[2] = {{.color = {{0.f, 0.f, 0.f, 0.f}}}, {.depthStencil = {1.f, 0U}}};
    const VkRenderPassBeginInfo render = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = resume ? target->resume_render_pass : target->transmission_render_pass,
        .framebuffer = target->framebuffers[0],
        .renderArea = {.extent = target->extent},
        .clearValueCount = resume ? 0U : 2U,
        .pClearValues = clear,
    };
    vkCmdBeginRenderPass(command, &render, VK_SUBPASS_CONTENTS_INLINE);
}

static VkRect2D graphics_optical_scissor(const sulfur_graphics_target *capture, VkRect2D pane)
{
    return (VkRect2D){
        .offset = pane.offset,
        .extent = {pane.extent.width + 2U * capture->transmission_padding[0],
                   pane.extent.height + 2U * capture->transmission_padding[1]},
    };
}

static void graphics_optical_draw(const sulfur_graphics_target *capture, const sulfur_graphics_target *source,
    struct sulfur_graphics_draw *draw, VkRect2D pane, bool extend)
{
    const float x = (float)capture->transmission_padding[0], y = (float)capture->transmission_padding[1];
    const float scale = capture->transmission_projection_scale > 0.f ? capture->transmission_projection_scale : 1.f;
    const float scale_x = (float)source->extent.width / capture->extent.width * scale;
    const float scale_y = (float)source->extent.height / capture->extent.height * scale;
    const float center_x = .5f * source->extent.width, center_y = .5f * source->extent.height;
    for (size_t column = 0U; column < 4U; ++column) {
        draw->transform.m[column] *= scale_x;
        draw->transform.m[4U + column] *= scale_y;
    }
    draw->clip[0] = extend && draw->clip[0] <= pane.offset.x ? draw->clip[0] :
        (draw->clip[0] - center_x) * scale + center_x + x;
    draw->clip[1] = extend && draw->clip[1] <= pane.offset.y ? draw->clip[1] :
        (draw->clip[1] - center_y) * scale + center_y + y;
    draw->clip[2] = extend && draw->clip[2] >= pane.offset.x + (float)pane.extent.width ? draw->clip[2] + 2.f * x :
        (draw->clip[2] - center_x) * scale + center_x + x;
    draw->clip[3] = extend && draw->clip[3] >= pane.offset.y + (float)pane.extent.height ? draw->clip[3] + 2.f * y :
        (draw->clip[3] - center_y) * scale + center_y + y;
}

static size_t graphics_optical_run(const struct sulfur_graphics_draw *draws, size_t first, size_t limit)
{
    const uint32_t primitive_end = draws[first].primitive_end;
    bool transmission = false;
    size_t end = first;
    while (end < limit && draws[end].use_material &&
        (draws[end].transmission || draws[end].blended_material) && draws[end].primitive_end == primitive_end) {
        transmission |= draws[end].transmission;
        ++end;
    }
    return transmission ? end : first;
}

static sulfur_status graphics_submit_optical_peel(sulfur_graphics_target *capture,
    sulfur_graphics_target *visibility, uint64_t *covered)
{
    sulfur_device *device = capture->context->device;
    const VkCommandBuffer command = capture->command_buffer;
    const VkQueryPool query = visibility->optical_peel_query;
    const VkFence fence = visibility->fence;
    VkResult result = vkEndCommandBuffer(command);
    if (result == VK_SUCCESS) {
        result = vkResetFences(device->logical, 1U, &fence);
    }
    if (result == VK_SUCCESS) {
        const VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .commandBufferCount = 1U, .pCommandBuffers = &command};
        result = sulfur_device_queue_submit(device, 1U, &submit, fence);
        visibility->fence_submitted = result == VK_SUCCESS;
    }
    if (result == VK_SUCCESS) {
        result = sulfur_device_wait_fences(device, 1U, &fence, VK_TRUE, UINT64_MAX);
        visibility->fence_submitted = false;
    }
    if (result == VK_SUCCESS) {
        result = vkGetQueryPoolResults(device->logical, query, 0U, 1U, sizeof(*covered), covered, sizeof(*covered),
            VK_QUERY_RESULT_64_BIT);
    }
    if (result == VK_SUCCESS) {
        result = vkResetCommandBuffer(command, 0U);
    }
    if (result == VK_SUCCESS) {
        const VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        result = vkBeginCommandBuffer(command, &begin);
    }
    return sulfur_vk_status(result);
}

static sulfur_status graphics_record_optical_order(sulfur_graphics_target *capture, sulfur_graphics_target *visibility,
    const sulfur_graphics_target *source, size_t first, size_t end, VkRect2D pane, uint32_t encoding)
{
    VkCommandBuffer command = capture->command_buffer;
    const VkCommandBuffer previous = visibility->command_buffer;
    visibility->command_buffer = command;
    sulfur_graphics_context *context = capture->context;
    const VkViewport viewport = {.width = (float)capture->extent.width, .height = (float)capture->extent.height, .maxDepth = 1.f};
    const VkRect2D scissor = graphics_optical_scissor(capture, pane);
    const VkClearValue clear[] = {{.color = {{0.f, 0.f, 0.f, 0.f}}}, {.depthStencil = {0.f, 0U}}};
    const VkRenderPassBeginInfo pass = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = visibility->render_pass,
        .framebuffer = visibility->framebuffers[0], .renderArea = {.extent = visibility->extent},
        .clearValueCount = 2U, .pClearValues = clear,
    };
    const VkMemoryBarrier gather = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
    const VkMemoryBarrier ready = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT};
    const VkMemoryBarrier depth = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT};
    const VkPipelineStageFlags tests = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    const uint32_t width = capture->extent.width, height = capture->extent.height;
    const uint32_t first_chunk = visibility->depth_format == VK_FORMAT_D32_SFLOAT ? 0U : 1U;
    const uint32_t last_chunk = first_chunk == 0U ? 0U : 3U;
    const VkQueryPool query = visibility->optical_peel_query;
    graphics_capture_transmission(capture);
    visibility->transmission_projection_scale = capture->transmission_projection_scale;
    visibility->optical_order_key = UINT32_MAX;
    bool continued = false;
    sulfur_status status;
    for (;;) {
        vkCmdResetQueryPool(command, query, 0U, 1U);
        for (uint32_t chunk = first_chunk; chunk <= last_chunk; ++chunk) {
            visibility->optical_order_index = (chunk << 1U) | (uint32_t)continued;
            vkCmdPipelineBarrier(command, tests, tests, 0U, 1U, &depth, 0U, NULL, 0U, NULL);
            vkCmdBeginRenderPass(command, &pass, VK_SUBPASS_CONTENTS_INLINE);
            vkCmdSetViewport(command, 0U, 1U, &viewport);
            vkCmdSetScissor(command, 0U, 1U, &scissor);
            if (chunk == last_chunk) {
                vkCmdBeginQuery(command, query, 0U, 0U);
            }
            for (size_t i = first; i < end; ++i) {
                struct sulfur_graphics_draw draw = source->draws[i];
                graphics_optical_draw(capture, source, &draw, pane, true);
                draw.pipeline_state |= 3U;
                graphics_record_geometry(visibility, &draw, encoding);
            }
            if (chunk == last_chunk) {
                vkCmdEndQuery(command, query, 0U);
            }
            vkCmdEndRenderPass(command);
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                0U, 1U, &gather, 0U, NULL, 0U, NULL);
            vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, context->optical_depth_pipeline);
            vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, context->material_pack_pipeline_layout,
                0U, 1U, &source->optical_order_set, 0U, NULL);
            const uint32_t push[] = {width, height, chunk};
            vkCmdPushConstants(command, context->material_pack_pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0U, sizeof(push), push);
            vkCmdDispatch(command, (width + 7U) / 8U, (height + 7U) / 8U, 1U);
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                0U, 1U, &ready, 0U, NULL, 0U, NULL);
        }
        uint64_t covered;
        status = graphics_submit_optical_peel(capture, visibility, &covered);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        if (covered != 0U && continued) {
            graphics_capture_transmission(capture);
        }
        graphics_begin_transmission_pass(capture, true);
        vkCmdSetViewport(command, 0U, 1U, &viewport);
        vkCmdSetScissor(command, 0U, 1U, &scissor);
        if (covered == 0U) {
            capture->optical_order_key = 2U;
            for (size_t i = first; i < end; ++i) {
                struct sulfur_graphics_draw draw = source->draws[i];
                if ((draw.pipeline_state & 2U) != 0U) {
                    graphics_optical_draw(capture, source, &draw, pane, true);
                    graphics_record_geometry(capture, &draw, encoding);
                }
            }
            break;
        }
        capture->optical_order_key = 1U;
        for (size_t i = first; i < end; ++i) {
            struct sulfur_graphics_draw draw = source->draws[i];
            graphics_optical_draw(capture, source, &draw, pane, true);
            draw.pipeline_state &= ~2U;
            graphics_record_geometry(capture, &draw, encoding);
        }
        vkCmdEndRenderPass(command);
        continued = true;
    }
    capture->optical_order_key = 0U;
    visibility->optical_order_key = 0U;
    visibility->optical_order_index = 0U;
    visibility->command_buffer = previous;
    return status;
}

static sulfur_status graphics_record_range(sulfur_graphics_target *target,
                                   size_t primitive_start, size_t primitive_end,
                                   size_t draw_start, size_t draw_end, uint32_t srgb,
                                   VkRect2D pane_scissor)
{
    const sulfur_graphics_target *source = target->optical_source != NULL ? target->optical_source : target;
    const struct sulfur_graphics_draw *draws = source->draws;
    if (pane_scissor.extent.width == 0U || pane_scissor.extent.height == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (source != target) {
        const VkRect2D extended = graphics_optical_scissor(target, pane_scissor);
        vkCmdSetScissor(target->command_buffer, 0U, 1U, &extended);
    }
    uint32_t next_primitive = (uint32_t)primitive_start;
    for (size_t i = draw_start; i < draw_end; ++i) {
        if (next_primitive < draws[i].primitive_end) {
            target->soft_depth_current = false;
        }
        graphics_record_primitives(target, next_primitive,
                                   draws[i].primitive_end, srgb);
        const size_t ordered_end = source != target && source->optical_visibility != NULL ?
            graphics_optical_run(draws, i, draw_end) : i;
        if (ordered_end != i) {
            target->soft_depth_current = false;
            vkCmdEndRenderPass(target->command_buffer);
            sulfur_status status = graphics_record_optical_order(target, source->optical_visibility, source, i, ordered_end,
                pane_scissor, srgb);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            next_primitive = draws[i].primitive_end;
            i = ordered_end - 1U;
            continue;
        }
        struct sulfur_graphics_draw optical_draw;
        const struct sulfur_graphics_draw *draw = &draws[i];
        VkRect2D draw_scissor = pane_scissor;
        if (source != target && draw->composite_mode == 0U) {
            optical_draw = *draw;
            graphics_optical_draw(target, source, &optical_draw, pane_scissor, draw->native_record == NULL);
            draw = &optical_draw;
            if (draw->native_record != NULL) {
                draw_scissor.offset.x += (int32_t)target->transmission_padding[0];
                draw_scissor.offset.y += (int32_t)target->transmission_padding[1];
            } else {
                draw_scissor = graphics_optical_scissor(target, pane_scissor);
                optical_draw.composite_rect[0] += (float)target->transmission_padding[0];
                optical_draw.composite_rect[1] += (float)target->transmission_padding[1];
            }
        }
        if (draw->soft && !target->soft_depth_current) {
            graphics_capture_soft_depth(target, source != target);
        } else if (!draw->soft) {
            target->soft_depth_current = false;
        }
        if (draw->shader != NULL) {
            graphics_record_shader(target, draw, draw_scissor, srgb >= 2U ? 2U : srgb);
        } else if (draw->native_record != NULL) {
            graphics_record_native(target, draw, draw_scissor);
            if (source != target) {
                const VkRect2D extended = graphics_optical_scissor(target, pane_scissor);
                vkCmdSetScissor(target->command_buffer, 0U, 1U, &extended);
            }
        } else if (draw->composite_mode != 0U) {
            graphics_record_composite(target, draw, srgb);
        } else {
            graphics_record_geometry(target, draw, srgb);
        }
        next_primitive = draws[i].primitive_end;
    }
    graphics_record_primitives(target, next_primitive, (uint32_t)primitive_end, srgb);
    return SULFUR_STATUS_SUCCESS;
}

static int graphics_compare_panes(const void *left, const void *right)
{
    const struct sulfur_graphics_pane_segment *a = left;
    const struct sulfur_graphics_pane_segment *b = right;
    if (a->stacking_order != b->stacking_order) {
        return a->stacking_order < b->stacking_order ? -1 : 1;
    }
    if (a->pane_index != b->pane_index) {
        return a->pane_index < b->pane_index ? -1 : 1;
    }
    if (a->sequence != b->sequence) {
        return a->sequence < b->sequence ? -1 : 1;
    }
    return 0;
}

static sulfur_status graphics_prepare_transmission_passes(sulfur_graphics_target *target)
{
    if (target->transmission_render_pass != VK_NULL_HANDLE) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = graphics_make_color_pass(target, true, false, &target->transmission_render_pass);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = graphics_make_color_pass(target, true, true, &target->resume_render_pass);
        if (status != SULFUR_STATUS_SUCCESS) {
            vkDestroyRenderPass(target->context->device->logical, target->transmission_render_pass, NULL);
            target->transmission_render_pass = VK_NULL_HANDLE;
        }
    }
    return status;
}

static sulfur_status graphics_prepare_transmission(sulfur_graphics_target *target)
{
    if (target->transmission_image != NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    if ((!target->offscreen && !target->transfer_source) || target->shadow_atlas) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    VkFormatProperties properties;
    vkGetPhysicalDeviceFormatProperties(target->context->device->physical, target->format, &properties);
    const VkFormatFeatureFlags required = VK_FORMAT_FEATURE_TRANSFER_DST_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    if ((properties.optimalTilingFeatures & required) != required) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_graphics_texture *texture = calloc(1U, sizeof(*texture));
    if (texture == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    texture->context = target->context;
    texture->mip_levels = 1U;
    texture->view_type = VK_IMAGE_VIEW_TYPE_2D;
    texture->shared_samplers = true;
    const VkImageCreateInfo image = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D, .format = target->format,
        .extent = {target->extent.width, target->extent.height, 1U},
        .mipLevels = 1U, .arrayLayers = 1U, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    sulfur_status status = graphics_make_color_image(texture, &image, target->budget);
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_graphics_map_sampling sampling = {
            .sampler = {.wrap_u = SULFUR_TEXTURE_WRAP_CLAMP, .wrap_v = SULFUR_TEXTURE_WRAP_CLAMP},
        };
        const sulfur_graphics_material_map map = {texture, SULFUR_GRAPHICS_FILTER_LINEAR};
        status = graphics_material_sampler(target->context, sampling, map, &texture->samplers[SULFUR_GRAPHICS_FILTER_LINEAR]);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = graphics_prepare_transmission_passes(target);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        graphics_texture_cleanup(texture);
        return status;
    }
    target->transmission_image = texture;
    return SULFUR_STATUS_SUCCESS;
}

static void graphics_projected_capture_ndc(const sulfur_graphics_target *target, float *ndc_x, float *ndc_y)
{
    *ndc_x = 1.f;
    *ndc_y = 1.f;
    for (size_t i = 0U; i < target->draw_count; ++i) {
        const struct sulfur_graphics_draw *draw = &target->draws[i];
        if (draw->geometry == NULL) {
            continue;
        }
        const sulfur_graphics_geometry *geometry = draw->geometry;
        const uint32_t instances = draw->instance_count != 0U ? draw->instance_count : 1U;
        const size_t stride = geometry->has_normals ? SULFUR_GRAPHICS_VERTEX_STRIDE :
            SULFUR_GRAPHICS_VERTEX_STRIDE_WITHOUT_NORMALS;
        const bool sized = geometry->vertex_count != 0U && stride != 0U &&
            (size_t)geometry->vertex_count <= SIZE_MAX / stride;
        const size_t bytes = sized ? (size_t)geometry->vertex_count * stride : 0U;
        void *mapped = NULL;
        const bool vertices = geometry->vertices != NULL && bytes != 0U &&
            sulfur_buffer_map(geometry->vertices, geometry->vertex_offset, bytes, SULFUR_MAP_READ, &mapped) ==
                SULFUR_STATUS_SUCCESS;
        for (uint32_t instance = 0U; instance < instances; ++instance) {
            sulfur_mat4f transform = draw->transform;
            if (draw->instance_data_offset != 0U) {
                sulfur_mat4f model = sulfur_mat4f_identity();
                const size_t offset = (size_t)draw->aux_offset + draw->instance_data_offset +
                    (uint64_t)draw->instance_data_stride * instance;
                for (unsigned row = 0U; row < 3U; ++row) {
                    memcpy(model.m + 4U * row, target->aux[offset + row].v, 4U * sizeof(float));
                }
                transform = sulfur_transform_compose_f32(transform, model);
            }
            if (vertices) {
                const float *positions = mapped;
                const size_t floats = stride / sizeof(float);
                for (uint32_t vertex = 0U; vertex < geometry->vertex_count; ++vertex) {
                    const float *position = positions + (size_t)vertex * floats;
                    const sulfur_vec4f clip = sulfur_mat4f_mul_vec(transform,
                        (sulfur_vec4f){position[0], position[1], position[2], 1.f});
                    if (clip.w > 0.f && clip.z >= 0.f && clip.z <= clip.w) {
                        const float reach_x = fabsf(clip.x / clip.w);
                        const float reach_y = fabsf(clip.y / clip.w);
                        if (isfinite(reach_x)) {
                            *ndc_x = fmaxf(*ndc_x, reach_x);
                        }
                        if (isfinite(reach_y)) {
                            *ndc_y = fmaxf(*ndc_y, reach_y);
                        }
                    }
                }
            } else {
                for (unsigned corner = 0U; corner < 8U; ++corner) {
                    const sulfur_vec4f point = {
                        (corner & 1U) != 0U ? geometry->bounds_max[0] : geometry->bounds_min[0],
                        (corner & 2U) != 0U ? geometry->bounds_max[1] : geometry->bounds_min[1],
                        (corner & 4U) != 0U ? geometry->bounds_max[2] : geometry->bounds_min[2],
                        1.f,
                    };
                    const sulfur_vec4f clip = sulfur_mat4f_mul_vec(transform, point);
                    if (clip.w > 0.f && clip.z >= 0.f && clip.z <= clip.w) {
                        const float reach_x = fabsf(clip.x / clip.w);
                        const float reach_y = fabsf(clip.y / clip.w);
                        if (isfinite(reach_x)) {
                            *ndc_x = fmaxf(*ndc_x, reach_x);
                        }
                        if (isfinite(reach_y)) {
                            *ndc_y = fmaxf(*ndc_y, reach_y);
                        }
                    }
                }
            }
        }
        if (vertices) {
            (void)sulfur_buffer_unmap(geometry->vertices);
        }
    }
}

static sulfur_status graphics_prepare_optical_target(sulfur_graphics_target *target)
{
    target->linear_optical_frame = false;
    bool transmission = false, native_work = false;
    for (size_t i = 0U; i < target->draw_count; ++i) {
        const struct sulfur_graphics_draw *draw = &target->draws[i];
        transmission |= draw->transmission;
        native_work |= draw->native_record != NULL || draw->shader != NULL;
    }
    target->post_frame = !target->shadow_atlas && sulfur_post_process_active(&target->post_settings);
    if (!transmission && !target->post_frame) {
        return SULFUR_STATUS_SUCCESS;
    }
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(target->context->device->physical, &properties);
    const VkPhysicalDeviceLimits *limits = &properties.limits;
    const uint32_t max_width = limits->maxFramebufferWidth < limits->maxViewportDimensions[0] ?
        limits->maxFramebufferWidth : limits->maxViewportDimensions[0];
    const uint32_t max_height = limits->maxFramebufferHeight < limits->maxViewportDimensions[1] ?
        limits->maxFramebufferHeight : limits->maxViewportDimensions[1];
    const uint32_t width = target->extent.width, height = target->extent.height;
    uint32_t pad_x = width / 2U, pad_y = height / 2U;
    if (pad_x > 256U) {
        pad_x = 256U;
    }
    if (pad_y > 256U) {
        pad_y = 256U;
    }
    float ndc_x = 1.f, ndc_y = 1.f;
    if (transmission && target->pane_segment_count == 0U && !native_work) {
        graphics_projected_capture_ndc(target, &ndc_x, &ndc_y);
        const float default_cover_x = width != 0U ? (float)(width + 2U * pad_x) / (float)width : 1.f;
        const float default_cover_y = height != 0U ? (float)(height + 2U * pad_y) / (float)height : 1.f;
        float cover_x = ndc_x > default_cover_x ? ndc_x / .98f : default_cover_x;
        float cover_y = ndc_y > default_cover_y ? ndc_y / .98f : default_cover_y;
        const float max_cover_x = width != 0U ? (float)max_width / (float)width : 1.f;
        const float max_cover_y = height != 0U ? (float)max_height / (float)height : 1.f;
        if (cover_x > max_cover_x) {
            cover_x = max_cover_x;
        }
        if (cover_y > max_cover_y) {
            cover_y = max_cover_y;
        }
        const uint32_t need_width = (uint32_t)ceilf((float)width * cover_x);
        const uint32_t need_height = (uint32_t)ceilf((float)height * cover_y);
        const uint32_t need_pad_x = need_width > width ? (need_width - width + 1U) / 2U : 0U;
        const uint32_t need_pad_y = need_height > height ? (need_height - height + 1U) / 2U : 0U;
        if (need_pad_x > pad_x) {
            pad_x = need_pad_x;
        }
        if (need_pad_y > pad_y) {
            pad_y = need_pad_y;
        }
    }
    const uint32_t spare_x = max_width > width ? (max_width - width) / 2U : 0U;
    const uint32_t spare_y = max_height > height ? (max_height - height) / 2U : 0U;
    pad_x = pad_x < spare_x ? pad_x : spare_x;
    pad_y = pad_y < spare_y ? pad_y : spare_y;
    if (target->transmission_target != NULL) {
        const sulfur_graphics_target *existing = target->transmission_target;
        if (existing->transmission_padding[0] < pad_x || existing->transmission_padding[1] < pad_y ||
            existing->extent.width != width + 2U * existing->transmission_padding[0] ||
            existing->extent.height != height + 2U * existing->transmission_padding[1]) {
            if (target->optical_visibility != NULL) {
                sulfur_graphics_target_destroy(target->optical_visibility);
                target->optical_visibility = NULL;
            }
            sulfur_graphics_target_destroy(target->transmission_target);
            target->transmission_target = NULL;
        }
    }
    if (target->transmission_target == NULL) {
        const bool hdr = target->format == VK_FORMAT_R32G32B32A32_SFLOAT;
        const VkFormat formats[] = {hdr ? target->format : VK_FORMAT_R16G16B16A16_SFLOAT,
            VK_FORMAT_R32G32B32A32_SFLOAT};
        sulfur_status status = SULFUR_STATUS_UNSUPPORTED;
        for (size_t i = 0U; i < (hdr ? 1U : 2U) && status == SULFUR_STATUS_UNSUPPORTED; ++i) {
            status = graphics_offscreen_target_create(target->context, width + 2U * pad_x, height + 2U * pad_y,
                formats[i], target->budget, 0U, &target->transmission_target);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        target->transmission_target->transmission_padding[0] = pad_x;
        target->transmission_target->transmission_padding[1] = pad_y;
    }
    sulfur_graphics_target *capture = target->transmission_target;
    const float capture_cover_x = width != 0U ? (float)capture->extent.width / (float)width : 1.f;
    const float capture_cover_y = height != 0U ? (float)capture->extent.height / (float)height : 1.f;
    float scale = 1.f;
    if (ndc_x > capture_cover_x) {
        scale = fminf(scale, .98f * capture_cover_x / ndc_x);
    }
    if (ndc_y > capture_cover_y) {
        scale = fminf(scale, .98f * capture_cover_y / ndc_y);
    }
    capture->transmission_projection_scale = scale;
    sulfur_status status = graphics_prepare_transmission(capture);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = graphics_make_composite_pipelines(target);
    }
    target->linear_optical_frame = status == SULFUR_STATUS_SUCCESS;
    return status;
}

static sulfur_status graphics_sampled_material_view(sulfur_graphics_texture *texture, bool numeric,
    VkImageView *view, uint32_t *levels)
{
    *view = texture->view;
    *levels = texture->mip_levels;
    const VkFormat data_format = graphics_texture_data_format(texture->upload_format);
    if (!numeric || data_format == texture->upload_format) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (texture->numeric_mips != NULL) {
        *view = texture->numeric_mips->view;
        *levels = texture->numeric_mips->mip_levels;
        return SULFUR_STATUS_SUCCESS;
    }
    *levels = texture->authored_levels ? texture->mip_levels : 1U;
    if (texture->data_view == VK_NULL_HANDLE) {
        const VkImageViewCreateInfo info = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = texture->image, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = data_format,
            .components = texture->components,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, *levels, texture->separate_data, 1U},
        };
        const VkResult result = vkCreateImageView(texture->context->device->logical, &info, NULL, &texture->data_view);
        if (result != VK_SUCCESS) {
            return sulfur_vk_status(result);
        }
    }
    *view = texture->data_view;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status graphics_make_material_compute_pipeline(sulfur_graphics_context *context,
    const unsigned char *code, size_t size, VkPipeline *pipeline)
{
    VkDevice device = context->device->logical;
    VkResult result = VK_SUCCESS;
    VkShaderModule module = VK_NULL_HANDLE;
    sulfur_cache_entry *shader_entry = NULL;
    if (result == VK_SUCCESS) {
        const VkShaderModuleCreateInfo info = {
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .codeSize = size,
            .pCode = (const uint32_t *)code,
        };
        result = sulfur_device_acquire_shader(context->device, &info, &module, &shader_entry);
    }
    if (result == VK_SUCCESS) {
        const VkComputePipelineCreateInfo info = {
            .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module, .pName = "main"},
            .layout = context->material_pack_pipeline_layout,
        };
        result = vkCreateComputePipelines(device, sulfur_device_pipeline_cache(context->device), 1U, &info, NULL, pipeline);
    }
    sulfur_device_release_shader(context->device, module, shader_entry);
    return sulfur_vk_status(result);
}
static sulfur_status graphics_prepare_material_pack_pipeline(sulfur_graphics_context *context)
{
    if (context->material_pack_pipeline != VK_NULL_HANDLE) {
        return SULFUR_STATUS_SUCCESS;
    }
    VkDevice device = context->device->logical;
    VkResult result = VK_SUCCESS;
    if (context->material_pack_layout == VK_NULL_HANDLE) {
        const VkDescriptorSetLayoutBinding bindings[] = {
            {0U, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1U, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
            {1U, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1U, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        };
        const VkDescriptorSetLayoutCreateInfo info = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2U, .pBindings = bindings,
        };
        result = vkCreateDescriptorSetLayout(device, &info, NULL, &context->material_pack_layout);
    }
    if (result == VK_SUCCESS && context->material_pack_pipeline_layout == VK_NULL_HANDLE) {
        const VkPushConstantRange push = {VK_SHADER_STAGE_COMPUTE_BIT, 0U, 4U * sizeof(uint32_t)};
        const VkPipelineLayoutCreateInfo info = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount = 1U, .pSetLayouts = &context->material_pack_layout,
            .pushConstantRangeCount = 1U, .pPushConstantRanges = &push,
        };
        result = vkCreatePipelineLayout(device, &info, NULL, &context->material_pack_pipeline_layout);
    }
    return result != VK_SUCCESS ? sulfur_vk_status(result) : graphics_make_material_compute_pipeline(context,
        sulfur_graphics_material_pack_spirv, sizeof(sulfur_graphics_material_pack_spirv), &context->material_pack_pipeline);
}


static sulfur_status graphics_prepare_packed_maps(sulfur_graphics_target *target)
{
    sulfur_graphics_context *context = target->context;
    const VkDevice device = context->device->logical;
    target->material_pack_count = 0U;
    const uint64_t limit = context->device->info->limits.max_storage_buffer_range / sizeof(sulfur_vec4f);
    uint64_t texel_count = 0U;
    for (size_t i = 0U; i < target->draw_count; ++i) {
        const struct sulfur_graphics_draw *draw = &target->draws[i];
        if (draw->material_layout != GRAPHICS_MATERIAL_PACKED) {
            continue;
        }
        for (uint32_t j = 0U; j < SULFUR_PBR_LAYER_MAP_COUNT; ++j) {
            const sulfur_graphics_material_map map = draw->material_maps[SULFUR_GRAPHICS_BASE_MATERIAL_MAP_COUNT + j];
            if (map.texture == NULL) {
                continue;
            }
            const uint32_t slot = SULFUR_GRAPHICS_BASE_MATERIAL_SAMPLING_COUNT + j;
            VkImageView view;
            uint32_t levels;
            const bool numeric = (draw->material_data_maps & (1U << slot)) != 0U;
            sulfur_status status = graphics_sampled_material_view(map.texture, numeric, &view, &levels);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            size_t job_index = 0U;
            while (job_index < target->material_pack_count &&
                target->material_pack_jobs[job_index].image.imageView != view) {
                ++job_index;
            }
            if (job_index == target->material_pack_count) {
                status = graphics_reserve((void **)&target->material_pack_jobs, &target->material_pack_job_capacity,
                    target->material_pack_count + 1U, sizeof(*target->material_pack_jobs));
                if (status != SULFUR_STATUS_SUCCESS) {
                    return status;
                }
                const uint32_t width = map.texture->width, height = map.texture->height;
                target->material_pack_jobs[target->material_pack_count++] = (struct graphics_material_pack_job){
                    .image = {.sampler = draw->material_samplers[slot], .imageView = view,
                        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                    .offset = (uint32_t)texel_count, .width = width, .height = height, .levels = levels,
                };
                uint32_t w = width, h = height;
                for (uint32_t level = 0U; level < levels; ++level) {
                    const uint64_t texels = (uint64_t)w * h;
                    if (texels > limit - texel_count) {
                        return SULFUR_STATUS_INVALID_RANGE;
                    }
                    texel_count += texels;
                    w = w > 1U ? w / 2U : 1U;
                    h = h > 1U ? h / 2U : 1U;
                }
            }
            const struct graphics_material_pack_job *job = &target->material_pack_jobs[job_index];
            const uint32_t values[] = {job->offset, job->width, job->height, job->levels};
            memcpy(target->aux[draw->aux_offset + draw->packed_material_offset + 2U * j].v, values, sizeof(values));
        }
    }
    if (target->material_pack_count == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = graphics_prepare_material_pack_pipeline(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const uint64_t bytes = texel_count * sizeof(sulfur_vec4f);
    if (target->packed_material == NULL || target->packed_material->size < bytes) {
        sulfur_buffer_destroy(target->packed_material);
        target->packed_material = NULL;
        const sulfur_buffer_description desc = {
            .size = bytes, .usage = SULFUR_BUFFER_STORAGE, .preference = SULFUR_MEMORY_DEVICE,
        };
        status = sulfur_buffer_create_budgeted(context->device, &desc, target->budget, &target->packed_material);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    VkResult result;
    if (target->material_pack_count > target->material_pack_capacity) {
        const uint32_t count = (uint32_t)target->material_pack_count;
        const VkDescriptorPoolSize sizes[] = {
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, count}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, count},
        };
        const VkDescriptorPoolCreateInfo info = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = count, .poolSizeCount = 2U,
            .pPoolSizes = sizes,
        };
        VkDescriptorPool pool = VK_NULL_HANDLE;
        result = vkCreateDescriptorPool(device, &info, NULL, &pool);
        if (result == VK_SUCCESS) {
            vkDestroyDescriptorPool(device, target->material_pack_pool, NULL);
            target->material_pack_pool = pool;
            target->material_pack_capacity = count;
        }
    } else {
        result = vkResetDescriptorPool(device, target->material_pack_pool, 0U);
    }
    if (result != VK_SUCCESS) {
        return sulfur_vk_status(result);
    }
    const VkDescriptorSetAllocateInfo allocate = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = target->material_pack_pool,
        .descriptorSetCount = 1U, .pSetLayouts = &context->material_pack_layout,
    };
    const VkDescriptorBufferInfo buffer = {.buffer = target->packed_material->handle, .range = bytes};
    for (size_t i = 0U; i < target->material_pack_count; ++i) {
        struct graphics_material_pack_job *job = &target->material_pack_jobs[i];
        result = vkAllocateDescriptorSets(device, &allocate, &job->set);
        if (result != VK_SUCCESS) {
            return sulfur_vk_status(result);
        }
        const VkWriteDescriptorSet writes[] = {
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = job->set, .dstBinding = 0U,
             .descriptorCount = 1U, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &job->image},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = job->set, .dstBinding = 1U,
             .descriptorCount = 1U, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &buffer},
        };
        vkUpdateDescriptorSets(device, 2U, writes, 0U, NULL);
    }
    return SULFUR_STATUS_SUCCESS;
}

static void graphics_record_packed_maps(sulfur_graphics_target *target)
{
    if (target->material_pack_count == 0U) {
        return;
    }
    VkCommandBuffer command = target->command_buffer;
    sulfur_graphics_context *context = target->context;
    const VkMemoryBarrier source = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
    };
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        0U, 1U, &source, 0U, NULL, 0U, NULL);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, context->material_pack_pipeline);
    for (size_t i = 0U; i < target->material_pack_count; ++i) {
        const struct graphics_material_pack_job *job = &target->material_pack_jobs[i];
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, context->material_pack_pipeline_layout,
            0U, 1U, &job->set, 0U, NULL);
        uint32_t width = job->width, height = job->height, offset = job->offset;
        for (uint32_t level = 0U; level < job->levels; ++level) {
            const uint32_t push[] = {offset, width, height, level};
            vkCmdPushConstants(command, context->material_pack_pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0U, sizeof(push), push);
            vkCmdDispatch(command, (width + 7U) / 8U, (height + 7U) / 8U, 1U);
            offset += width * height;
            width = width > 1U ? width / 2U : 1U;
            height = height > 1U ? height / 2U : 1U;
        }
    }
    const VkMemoryBarrier ready = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
    };
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        0U, 1U, &ready, 0U, NULL, 0U, NULL);
}

static sulfur_status graphics_prepare_materials(sulfur_graphics_target *target,
    const VkDescriptorBufferInfo *aux)
{
    size_t count = 0U;
    for (size_t i = 0U; i < target->draw_count; ++i) {
        count += target->draws[i].use_material;
    }
    if (count == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_graphics_context *context = target->context;
    const uint32_t map_count = SULFUR_GRAPHICS_MATERIAL_MAP_COUNT;
    if (count > UINT32_MAX / (map_count + 1U)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    VkDevice device = context->device->logical;
    for (size_t i = 0U; i < target->draw_count; ++i) {
        const struct sulfur_graphics_draw *draw = &target->draws[i];
        if (!draw->use_material) {
            continue;
        }
        const enum graphics_material_layout layout = draw->material_layout;
        if (context->material_descriptor_layout[layout] != VK_NULL_HANDLE) {
            continue;
        }
        VkDescriptorSetLayoutBinding bindings[5U + SULFUR_GRAPHICS_MATERIAL_MAP_COUNT] = {
            {.binding = 0U, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1U,
             .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT},
            {.binding = 1U + SULFUR_GRAPHICS_BASE_MATERIAL_MAP_COUNT, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
             .descriptorCount = 1U, .stageFlags = VK_SHADER_STAGE_VERTEX_BIT},
        };
        uint32_t binding_count = 2U;
        for (uint32_t j = 0U; j < map_count; ++j) {
            if (graphics_material_binding_used(layout, j)) {
                bindings[binding_count++] = (VkDescriptorSetLayoutBinding){
                    .binding = graphics_material_map_binding(j),
                    .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    .descriptorCount = 1U, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
                };
            }
        }
        if (layout == GRAPHICS_MATERIAL_PACKED) {
            bindings[binding_count++] = (VkDescriptorSetLayoutBinding){
                .binding = 25U, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1U, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
            };
        }
        bindings[binding_count++] = (VkDescriptorSetLayoutBinding){
            .binding = 26U, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1U, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        };
        bindings[binding_count++] = (VkDescriptorSetLayoutBinding){
            .binding = 27U, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = 1U, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        };
        const VkDescriptorSetLayoutCreateInfo info = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = binding_count, .pBindings = bindings,
        };
        VkResult result = vkCreateDescriptorSetLayout(device, &info, NULL, &context->material_descriptor_layout[layout]);
        if (result != VK_SUCCESS) {
            return sulfur_vk_status(result);
        }
    }
    if (context->material_neutral == NULL) {
        const uint8_t white[] = {255U, 255U, 255U, 255U};
        sulfur_status status = sulfur_graphics_texture_create(context, 1U, 1U, white,
                                                              &context->material_neutral);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    VkResult result;
    if (count > target->material_descriptor_capacity) {
        uint32_t capacity = (uint32_t)count;
        if (capacity < 16U) {
            capacity = 16U;
        } else if (capacity <= UINT32_MAX / (2U * (map_count + 1U))) {
            capacity *= 2U;
        }
        const VkDescriptorPoolSize sizes[] = {
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, capacity * 4U},
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, capacity * (map_count + 1U)},
        };
        const VkDescriptorPoolCreateInfo info = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .maxSets = capacity, .poolSizeCount = 2U, .pPoolSizes = sizes,
        };
        VkDescriptorPool pool = VK_NULL_HANDLE;
        result = vkCreateDescriptorPool(device, &info, NULL, &pool);
        if (result != VK_SUCCESS) {
            return sulfur_vk_status(result);
        }
        if (target->material_descriptor_pool != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device, target->material_descriptor_pool, NULL);
        }
        target->material_descriptor_pool = pool;
        target->material_descriptor_capacity = capacity;
    } else {
        result = vkResetDescriptorPool(device, target->material_descriptor_pool, 0U);
        if (result != VK_SUCCESS) {
            return sulfur_vk_status(result);
        }
    }
    VkDescriptorSetAllocateInfo allocate = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = target->material_descriptor_pool, .descriptorSetCount = 1U,
    };
    for (size_t i = 0U; i < target->draw_count; ++i) {
        struct sulfur_graphics_draw *draw = &target->draws[i];
        if (!draw->use_material) {
            continue;
        }
        allocate.pSetLayouts = &context->material_descriptor_layout[draw->material_layout];
        result = vkAllocateDescriptorSets(device, &allocate, &draw->material_set);
        if (result != VK_SUCCESS) {
            return sulfur_vk_status(result);
        }
        VkDescriptorImageInfo images[SULFUR_GRAPHICS_MATERIAL_MAP_COUNT];
        VkWriteDescriptorSet writes[5U + SULFUR_GRAPHICS_MATERIAL_MAP_COUNT] = {
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = draw->material_set,
             .dstBinding = 0U, .descriptorCount = 1U, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
             .pBufferInfo = aux},
        };
        uint32_t write_count = 1U;
        for (uint32_t j = 0U; j < map_count; ++j) {
            if (!graphics_material_binding_used(draw->material_layout, j)) {
                continue;
            }
            const bool layer = j >= SULFUR_GRAPHICS_BASE_MATERIAL_MAP_COUNT;
            const uint32_t slot = layer ?
                j - SULFUR_GRAPHICS_BASE_MATERIAL_MAP_COUNT + SULFUR_GRAPHICS_BASE_MATERIAL_SAMPLING_COUNT : j;
            const bool sampled_surface = layer || j < SULFUR_GRAPHICS_BASE_MATERIAL_SAMPLING_COUNT;
            const VkSampler sampler = sampled_surface ? draw->material_samplers[slot] : VK_NULL_HANDLE;
            if (j == 10U && draw->environment != NULL) {
                images[j] = sulfur_graphics_environment_specular(draw->reflection != NULL ? draw->reflection : draw->environment);
            } else {
                sulfur_graphics_material_map map = draw->material_maps[j];
                if (j == 2U && draw->transmission) {
                    const sulfur_graphics_target *capture = target->transmission_target;
                    map = (sulfur_graphics_material_map){capture->transmission_image, SULFUR_GRAPHICS_FILTER_LINEAR};
                }
                if (map.texture == NULL || j == 10U) {
                    map = (sulfur_graphics_material_map){context->material_neutral, SULFUR_GRAPHICS_FILTER_NEAREST};
                }
                VkImageView view;
                uint32_t levels;
                const bool numeric = sampled_surface && (draw->material_data_maps & (1U << slot)) != 0U;
                const sulfur_status status = graphics_sampled_material_view(map.texture, numeric, &view, &levels);
                if (status != SULFUR_STATUS_SUCCESS) {
                    return status;
                }
                images[j] = (VkDescriptorImageInfo){
                    .sampler = sampler != VK_NULL_HANDLE ? sampler : map.texture->samplers[map.filter], .imageView = view,
                    .imageLayout = map.texture->shadow ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL :
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                };
            }
            writes[write_count++] = (VkWriteDescriptorSet){
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = draw->material_set,
                .dstBinding = graphics_material_map_binding(j), .descriptorCount = 1U,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &images[j],
            };
        }
        const sulfur_buffer *attributes = draw->geometry->material_attributes;
        const VkDescriptorBufferInfo vertex_data = attributes != NULL ?
            (VkDescriptorBufferInfo){.buffer = attributes->handle, .range = VK_WHOLE_SIZE} : *aux;
        writes[write_count++] = (VkWriteDescriptorSet){
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = draw->material_set,
            .dstBinding = 1U + SULFUR_GRAPHICS_BASE_MATERIAL_MAP_COUNT, .descriptorCount = 1U,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &vertex_data,
        };
        const VkDescriptorBufferInfo packed = {
            .buffer = target->packed_material != NULL ? target->packed_material->handle : VK_NULL_HANDLE,
            .range = VK_WHOLE_SIZE,
        };
        if (draw->material_layout == GRAPHICS_MATERIAL_PACKED) {
            writes[write_count++] = (VkWriteDescriptorSet){
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = draw->material_set,
                .dstBinding = 25U, .descriptorCount = 1U,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &packed,
            };
        }
        VkDescriptorBufferInfo optical = *aux;
        if (target->optical_order != NULL) {
            optical = (VkDescriptorBufferInfo){.buffer = target->optical_order->handle, .range = VK_WHOLE_SIZE};
        }
        writes[write_count++] = (VkWriteDescriptorSet){
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = draw->material_set,
            .dstBinding = 26U, .descriptorCount = 1U,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &optical,
        };
        const sulfur_graphics_target *recording = target->linear_optical_frame ? target->transmission_target : target;
        const VkDescriptorImageInfo scene_depth = {
            .sampler = context->material_neutral->samplers[SULFUR_GRAPHICS_FILTER_NEAREST],
            .imageView = draw->soft ? recording->soft_depth_view : context->material_neutral->view,
            .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
        writes[write_count++] = (VkWriteDescriptorSet){
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = draw->material_set,
            .dstBinding = 27U, .descriptorCount = 1U,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &scene_depth,
        };
        vkUpdateDescriptorSets(device, write_count, writes, 0U, NULL);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status graphics_prepare_optical_order(sulfur_graphics_target *target)
{
    if (!target->linear_optical_frame) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_graphics_target *capture = target->transmission_target;
    sulfur_graphics_context *context = target->context;
    const VkDevice device = context->device->logical;
    const uint64_t pixels = (uint64_t)capture->extent.width * capture->extent.height;
    const uint64_t bound = context->device->info->limits.max_storage_buffer_range / (2U * sizeof(uint32_t));
    if (bound < 1U || pixels == 0U || pixels > bound - 1U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_status status = graphics_prepare_material_pack_pipeline(context);
    if (status == SULFUR_STATUS_SUCCESS && context->optical_depth_pipeline == VK_NULL_HANDLE) {
        status = graphics_make_material_compute_pipeline(context, sulfur_graphics_optical_depth_spirv,
            sizeof(sulfur_graphics_optical_depth_spirv), &context->optical_depth_pipeline);
    }
    if (status == SULFUR_STATUS_SUCCESS && target->optical_visibility == NULL) {
        status = graphics_offscreen_target_create(context, capture->extent.width, capture->extent.height,
            capture->format, target->budget, 0U, &target->optical_visibility);
        if (status == SULFUR_STATUS_SUCCESS) {
            memcpy(target->optical_visibility->transmission_padding, capture->transmission_padding,
                sizeof(capture->transmission_padding));
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (target->optical_visibility->optical_peel_query == VK_NULL_HANDLE) {
        const VkQueryPoolCreateInfo info = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
            .queryType = VK_QUERY_TYPE_OCCLUSION, .queryCount = 1U};
        const VkResult result = vkCreateQueryPool(device, &info, NULL, &target->optical_visibility->optical_peel_query);
        if (result != VK_SUCCESS) {
            return sulfur_vk_status(result);
        }
    }
    const uint64_t bytes = (1U + pixels) * (2U * sizeof(uint32_t));
    if (target->optical_order == NULL || target->optical_order->size < bytes) {
        sulfur_buffer_destroy(target->optical_order);
        target->optical_order = NULL;
        const sulfur_buffer_description desc = {
            .size = bytes, .usage = SULFUR_BUFFER_STORAGE, .preference = SULFUR_MEMORY_DEVICE,
        };
        status = sulfur_buffer_create_budgeted(context->device, &desc, target->budget, &target->optical_order);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    if (target->optical_order_pool == VK_NULL_HANDLE) {
        const VkDescriptorPoolSize sizes[] = {
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1U}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1U},
        };
        const VkDescriptorPoolCreateInfo pool = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1U, .poolSizeCount = 2U, .pPoolSizes = sizes,
        };
        VkResult result = vkCreateDescriptorPool(device, &pool, NULL, &target->optical_order_pool);
        if (result == VK_SUCCESS) {
            const VkDescriptorSetAllocateInfo allocate = {
                .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = target->optical_order_pool,
                .descriptorSetCount = 1U, .pSetLayouts = &context->material_pack_layout,
            };
            result = vkAllocateDescriptorSets(device, &allocate, &target->optical_order_set);
            if (result != VK_SUCCESS) {
                vkDestroyDescriptorPool(device, target->optical_order_pool, NULL);
                target->optical_order_pool = VK_NULL_HANDLE;
            }
        }
        if (result != VK_SUCCESS) {
            return sulfur_vk_status(result);
        }
    }
    const sulfur_graphics_texture *texture = target->optical_visibility->offscreen_texture;
    const VkDescriptorImageInfo image = {texture->samplers[SULFUR_GRAPHICS_FILTER_NEAREST],
        texture->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkDescriptorBufferInfo buffer = {target->optical_order->handle, 0U, bytes};
    const VkWriteDescriptorSet writes[] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = target->optical_order_set, .dstBinding = 0U,
         .descriptorCount = 1U, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &image},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = target->optical_order_set, .dstBinding = 1U,
         .descriptorCount = 1U, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &buffer},
    };
    vkUpdateDescriptorSets(device, 2U, writes, 0U, NULL);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status graphics_prepare_depth_copy(sulfur_graphics_target *recording);

static sulfur_status graphics_prepare_soft_frame(sulfur_graphics_target *target)
{
    target->soft_frame = false;
    for (size_t i = 0U; i < target->draw_count; ++i) {
        target->soft_frame |= target->draws[i].soft;
    }
    if (!target->soft_frame) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_graphics_target *recording = target->linear_optical_frame ? target->transmission_target : target;
    sulfur_status status = graphics_prepare_transmission_passes(recording);
    return status == SULFUR_STATUS_SUCCESS ? graphics_prepare_depth_copy(recording) : status;
}

static sulfur_status graphics_prepare_depth_copy(sulfur_graphics_target *recording)
{
    if (recording->soft_depth_image != VK_NULL_HANDLE) {
        return SULFUR_STATUS_SUCCESS;
    }
    VkFormatProperties properties;
    vkGetPhysicalDeviceFormatProperties(recording->context->device->physical, recording->depth_format, &properties);
    if (!recording->depth_copyable ||
        (properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_status status = graphics_allocate_depth_image(recording, recording->extent.width, recording->extent.height,
        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &recording->soft_depth_image,
        &recording->soft_depth_memory, &recording->soft_depth_allocated_size, &recording->soft_depth_view);
    if (status != SULFUR_STATUS_SUCCESS) {
        graphics_release_depth_image(recording, &recording->soft_depth_image, &recording->soft_depth_memory,
            &recording->soft_depth_allocated_size, &recording->soft_depth_view);
    }
    return status;
}

static void graphics_copy_scene_depth(sulfur_graphics_target *target)
{
    VkCommandBuffer command = target->command_buffer;
    const VkImageSubresourceRange range = {VK_IMAGE_ASPECT_DEPTH_BIT, 0U, 1U, 0U, 1U};
    VkImageMemoryBarrier barriers[] = {
        {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
         .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
         .oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
         .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
         .image = target->depth_image, .subresourceRange = range},
        {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
         .srcAccessMask = VK_ACCESS_SHADER_READ_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
         .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
         .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
         .image = target->soft_depth_image, .subresourceRange = range},
    };
    const VkPipelineStageFlags tests = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    vkCmdPipelineBarrier(command, tests | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
        0U, 0U, NULL, 0U, NULL, 2U, barriers);
    const VkImageCopy copy = {
        .srcSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0U, 0U, 1U},
        .dstSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0U, 0U, 1U},
        .extent = {target->extent.width, target->extent.height, 1U},
    };
    vkCmdCopyImage(command, target->depth_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        target->soft_depth_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1U, &copy);
    barriers[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barriers[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    barriers[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barriers[0].newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    barriers[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barriers[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    barriers[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barriers[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, tests | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        0U, 0U, NULL, 0U, NULL, 2U, barriers);
}

static void graphics_capture_soft_depth(sulfur_graphics_target *target, bool optical)
{
    VkCommandBuffer command = target->command_buffer;
    vkCmdEndRenderPass(command);
    graphics_copy_scene_depth(target);
    if (optical) {
        graphics_begin_transmission_pass(target, true);
    } else {
        const VkRenderPassBeginInfo render = {
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
            .renderPass = target->resume_render_pass,
            .framebuffer = target->framebuffers[target->soft_image_index],
            .renderArea = {.extent = target->extent},
        };
        vkCmdBeginRenderPass(command, &render, VK_SUBPASS_CONTENTS_INLINE);
    }
    target->soft_depth_current = true;
}

static sulfur_status graphics_prepare_frame_materials(sulfur_graphics_target *target, const VkWriteDescriptorSet writes[3])
{
    sulfur_status status = graphics_prepare_optical_target(target);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = graphics_prepare_optical_order(target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = graphics_prepare_soft_frame(target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = graphics_prepare_post(target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = graphics_prepare_materials(target, writes[2].pBufferInfo);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (target->linear_optical_frame) {
        VkWriteDescriptorSet capture_writes[3];
        memcpy(capture_writes, writes, sizeof(capture_writes));
        for (uint32_t i = 0U; i < 3U; ++i) {
            capture_writes[i].dstSet = target->transmission_target->descriptor_set;
        }
        vkUpdateDescriptorSets(target->context->device->logical, 3U, capture_writes, 0U, NULL);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status graphics_record_color_ranges(sulfur_graphics_target *target, const sulfur_graphics_target *source,
    uint32_t srgb)
{
    const VkRect2D scissor = {.extent = source->extent};
    size_t primitive_start = 0U;
    size_t draw_start = 0U;
    for (size_t i = 0U; i < source->pane_segment_count; ++i) {
        const struct sulfur_graphics_pane_segment *segment = &source->pane_segments[i];
        sulfur_status status = graphics_record_range(target, primitive_start, segment->primitive_start,
                              draw_start, segment->draw_start, srgb, scissor);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        primitive_start = segment->primitive_end;
        draw_start = segment->draw_end;
    }
    sulfur_status status = graphics_record_range(target, primitive_start, source->primitive_count,
                          draw_start, source->draw_count, srgb, scissor);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (source->pane_segment_count > 1U) {
        qsort(source->pane_segments, source->pane_segment_count,
              sizeof(*source->pane_segments), graphics_compare_panes);
    }
    for (size_t i = 0U; i < source->pane_segment_count; ++i) {
        const struct sulfur_graphics_pane_segment *segment = &source->pane_segments[i];
        if (segment->visible) {
            if (segment->scissor.extent.width != 0U &&
                segment->scissor.extent.height != 0U) {
                const VkClearAttachment depth_clear = {
                    .aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT,
                    .clearValue = {.depthStencil = {1.0f, 0U}},
                };
                const VkClearRect clear_rect = {
                    .rect = source != target ? graphics_optical_scissor(target, segment->scissor) : segment->scissor,
                    .baseArrayLayer = 0U,
                    .layerCount = 1U,
                };
                vkCmdClearAttachments(target->command_buffer, 1U, &depth_clear,
                                      1U, &clear_rect);
            }
            vkCmdSetScissor(target->command_buffer, 0U, 1U, &segment->scissor);
            status = graphics_record_range(target, segment->primitive_start, segment->primitive_end,
                                  segment->draw_start, segment->draw_end, srgb,
                                  segment->scissor);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

struct graphics_post_image {
    VkImage image;
    VkDeviceMemory memory;
    VkDeviceSize allocated;
    VkImageView view;
    VkFramebuffer framebuffer;
};

enum {
    GRAPHICS_POST_SET_OCCLUSION,
    GRAPHICS_POST_SET_OCCLUSION_H,
    GRAPHICS_POST_SET_OCCLUSION_V,
    GRAPHICS_POST_SET_BRIGHT,
    GRAPHICS_POST_SET_BLOOM_H,
    GRAPHICS_POST_SET_BLOOM_V,
    GRAPHICS_POST_SET_FINAL,
    GRAPHICS_POST_SET_COUNT,
};

struct graphics_post {
    VkExtent2D occlusion_extent, bloom_extent;
    struct graphics_post_image occlusion[2], bloom[2];
    VkRenderPass occlusion_pass, bloom_pass;
    VkPipeline occlusion_pipeline, bloom_pipeline, final_pipeline;
    VkDescriptorSetLayout set_layout;
    VkPipelineLayout layout;
    VkDescriptorPool pool;
    VkDescriptorSet sets[GRAPHICS_POST_SET_COUNT];
    VkSampler linear, nearest;
    bool occlusion_frame, bloom_frame, lut_frame;
};

struct graphics_post_push {
    float matrix[16];
    float mapping[4];
    float frame[4];
    float params[4];
    uint32_t mode, flags;
    float exposure_ev;
    uint32_t tone_map;
};
static_assert(sizeof(struct graphics_post_push) == 128U, "post-processing push constants exceed 128 bytes");

static void graphics_post_release_images(sulfur_graphics_target *target, struct graphics_post_image images[2])
{
    for (uint32_t i = 0U; i < 2U; ++i) {
        if (images[i].framebuffer != VK_NULL_HANDLE) {
            vkDestroyFramebuffer(target->context->device->logical, images[i].framebuffer, NULL);
            images[i].framebuffer = VK_NULL_HANDLE;
        }
        graphics_release_depth_image(target, &images[i].image, &images[i].memory, &images[i].allocated,
            &images[i].view);
    }
}

static void graphics_destroy_post(sulfur_graphics_target *target)
{
    struct graphics_post *post = target->post;
    if (post == NULL) {
        return;
    }
    VkDevice device = target->context->device->logical;
    graphics_post_release_images(target, post->occlusion);
    graphics_post_release_images(target, post->bloom);
    const VkPipeline pipelines[] = {post->occlusion_pipeline, post->bloom_pipeline, post->final_pipeline};
    for (size_t i = 0U; i < sizeof(pipelines) / sizeof(pipelines[0]); ++i) {
        if (pipelines[i] != VK_NULL_HANDLE) {
            vkDestroyPipeline(device, pipelines[i], NULL);
        }
    }
    if (post->occlusion_pass != VK_NULL_HANDLE) {
        vkDestroyRenderPass(device, post->occlusion_pass, NULL);
    }
    if (post->bloom_pass != VK_NULL_HANDLE) {
        vkDestroyRenderPass(device, post->bloom_pass, NULL);
    }
    if (post->pool != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device, post->pool, NULL);
    }
    if (post->layout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device, post->layout, NULL);
    }
    if (post->set_layout != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(device, post->set_layout, NULL);
    }
    if (post->linear != VK_NULL_HANDLE) {
        vkDestroySampler(device, post->linear, NULL);
    }
    if (post->nearest != VK_NULL_HANDLE) {
        vkDestroySampler(device, post->nearest, NULL);
    }
    free(post);
    target->post = NULL;
}

static void graphics_frame_output(const sulfur_graphics_target *target, float *exposure_ev, uint32_t *tone_map)
{
    *exposure_ev = 0.f;
    *tone_map = 0U;
    const struct sulfur_graphics_draw *chosen = NULL;
    for (size_t i = 0U; i < target->draw_count && (chosen == NULL || !chosen->transmission); ++i) {
        const struct sulfur_graphics_draw *draw = &target->draws[i];
        if (draw->transmission || (chosen == NULL && draw->use_material)) {
            chosen = draw;
        }
    }
    if (chosen != NULL) {
        const float *settings = target->aux[chosen->aux_offset + 4U].v;
        *exposure_ev = settings[2];
        *tone_map = (uint32_t)settings[3];
    }
}

static sulfur_status graphics_post_render_pass(VkDevice device, VkFormat format, VkRenderPass *pass)
{
    const VkAttachmentDescription attachment = {
        .format = format, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    const VkAttachmentReference reference = {0U, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    const VkSubpassDescription subpass = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1U,
        .pColorAttachments = &reference,
    };
    const VkSubpassDependency dependencies[] = {
        {.srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0U,
         .srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
         .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT},
        {.srcSubpass = 0U, .dstSubpass = VK_SUBPASS_EXTERNAL,
         .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         .dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
         .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_SHADER_READ_BIT},
    };
    const VkRenderPassCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1U, .pAttachments = &attachment,
        .subpassCount = 1U, .pSubpasses = &subpass, .dependencyCount = 2U, .pDependencies = dependencies,
    };
    return sulfur_vk_status(vkCreateRenderPass(device, &info, NULL, pass));
}

static sulfur_status graphics_post_pipeline(sulfur_graphics_target *target, VkRenderPass pass, VkPipeline *pipeline)
{
    if (*pipeline != VK_NULL_HANDLE) {
        return SULFUR_STATUS_SUCCESS;
    }
    const VkShaderModuleCreateInfo vertex_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = sizeof(sulfur_graphics_vert_spirv), .pCode = (const uint32_t *)sulfur_graphics_vert_spirv,
    };
    const VkShaderModuleCreateInfo fragment_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = sizeof(sulfur_graphics_post_frag_spirv),
        .pCode = (const uint32_t *)sulfur_graphics_post_frag_spirv,
    };
    sulfur_device *device = target->context->device;
    VkShaderModule vertex = VK_NULL_HANDLE, fragment = VK_NULL_HANDLE;
    sulfur_cache_entry *vertex_entry = NULL, *fragment_entry = NULL;
    VkResult result = sulfur_device_acquire_shader(device, &vertex_info, &vertex, &vertex_entry);
    if (result == VK_SUCCESS) {
        result = sulfur_device_acquire_shader(device, &fragment_info, &fragment, &fragment_entry);
    }
    if (result == VK_SUCCESS) {
        const VkPipelineShaderStageCreateInfo stages[2] = {
            {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
             .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex, .pName = "main"},
            {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
             .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment, .pName = "main"},
        };
        const VkPipelineVertexInputStateCreateInfo vertex_input = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        };
        const VkPipelineInputAssemblyStateCreateInfo assembly = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
            .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
        };
        const VkPipelineViewportStateCreateInfo viewport = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1U, .scissorCount = 1U,
        };
        const VkPipelineRasterizationStateCreateInfo raster = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
            .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.f,
        };
        const VkPipelineMultisampleStateCreateInfo multisample = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
            .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
        };
        const VkPipelineDepthStencilStateCreateInfo depth_stencil = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        };
        const VkPipelineColorBlendAttachmentState blend_attachment = {
            .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                              VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
        };
        const VkPipelineColorBlendStateCreateInfo blend = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1U, .pAttachments = &blend_attachment,
        };
        const VkDynamicState states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        const VkPipelineDynamicStateCreateInfo dynamic = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
            .dynamicStateCount = 2U, .pDynamicStates = states,
        };
        const VkGraphicsPipelineCreateInfo info = {
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .stageCount = 2U, .pStages = stages, .pVertexInputState = &vertex_input,
            .pInputAssemblyState = &assembly, .pViewportState = &viewport, .pRasterizationState = &raster,
            .pMultisampleState = &multisample, .pDepthStencilState = &depth_stencil, .pColorBlendState = &blend,
            .pDynamicState = &dynamic, .layout = target->post->layout, .renderPass = pass,
        };
        result = vkCreateGraphicsPipelines(device->logical, sulfur_device_pipeline_cache(device), 1U, &info,
            NULL, pipeline);
    }
    if (fragment != VK_NULL_HANDLE) {
        sulfur_device_release_shader(device, fragment, fragment_entry);
    }
    if (vertex != VK_NULL_HANDLE) {
        sulfur_device_release_shader(device, vertex, vertex_entry);
    }
    return sulfur_vk_status(result);
}

static sulfur_status graphics_post_images(sulfur_graphics_target *target, struct graphics_post_image images[2],
    VkExtent2D *current, VkExtent2D extent, VkFormat format, VkRenderPass pass)
{
    if (images[0].image != VK_NULL_HANDLE && current->width == extent.width && current->height == extent.height) {
        return SULFUR_STATUS_SUCCESS;
    }
    graphics_post_release_images(target, images);
    *current = extent;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0U; i < 2U && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = graphics_allocate_target_image(target, extent.width, extent.height, format,
            VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
            &images[i].image, &images[i].memory, &images[i].allocated, &images[i].view);
        if (status == SULFUR_STATUS_SUCCESS) {
            const VkFramebufferCreateInfo info = {
                .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass, .attachmentCount = 1U,
                .pAttachments = &images[i].view, .width = extent.width, .height = extent.height, .layers = 1U,
            };
            status = sulfur_vk_status(vkCreateFramebuffer(target->context->device->logical, &info, NULL,
                &images[i].framebuffer));
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        graphics_post_release_images(target, images);
    }
    return status;
}

static sulfur_status graphics_post_layout(sulfur_graphics_target *target, struct graphics_post *post)
{
    if (post->pool != VK_NULL_HANDLE) {
        return SULFUR_STATUS_SUCCESS;
    }
    VkDevice device = target->context->device->logical;
    VkDescriptorSetLayoutBinding bindings[5];
    for (uint32_t i = 0U; i < 5U; ++i) {
        bindings[i] = (VkDescriptorSetLayoutBinding){
            .binding = i, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1U,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        };
    }
    const VkDescriptorSetLayoutCreateInfo set_info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 5U, .pBindings = bindings,
    };
    VkResult result = vkCreateDescriptorSetLayout(device, &set_info, NULL, &post->set_layout);
    if (result == VK_SUCCESS) {
        const VkPushConstantRange range = {VK_SHADER_STAGE_FRAGMENT_BIT, 0U, sizeof(struct graphics_post_push)};
        const VkPipelineLayoutCreateInfo info = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1U,
            .pSetLayouts = &post->set_layout, .pushConstantRangeCount = 1U, .pPushConstantRanges = &range,
        };
        result = vkCreatePipelineLayout(device, &info, NULL, &post->layout);
    }
    for (uint32_t i = 0U; i < 2U && result == VK_SUCCESS; ++i) {
        const VkFilter filter = i == 0U ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        const VkSamplerCreateInfo info = {
            .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = filter, .minFilter = filter,
            .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
            .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        };
        result = vkCreateSampler(device, &info, NULL, i == 0U ? &post->linear : &post->nearest);
    }
    if (result == VK_SUCCESS) {
        const VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 5U * GRAPHICS_POST_SET_COUNT};
        const VkDescriptorPoolCreateInfo info = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = GRAPHICS_POST_SET_COUNT,
            .poolSizeCount = 1U, .pPoolSizes = &size,
        };
        result = vkCreateDescriptorPool(device, &info, NULL, &post->pool);
    }
    if (result == VK_SUCCESS) {
        VkDescriptorSetLayout layouts[GRAPHICS_POST_SET_COUNT];
        for (uint32_t i = 0U; i < GRAPHICS_POST_SET_COUNT; ++i) {
            layouts[i] = post->set_layout;
        }
        const VkDescriptorSetAllocateInfo info = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = post->pool,
            .descriptorSetCount = GRAPHICS_POST_SET_COUNT, .pSetLayouts = layouts,
        };
        result = vkAllocateDescriptorSets(device, &info, post->sets);
        if (result != VK_SUCCESS) {
            vkDestroyDescriptorPool(device, post->pool, NULL);
            post->pool = VK_NULL_HANDLE;
        }
    }
    return sulfur_vk_status(result);
}

/* Allocates only the intermediates the enabled effects need, after the previous frame's fence. */
static sulfur_status graphics_prepare_post(sulfur_graphics_target *target)
{
    if (!target->post_frame) {
        if (target->post != NULL) {
            graphics_destroy_post(target);
        }
        return SULFUR_STATUS_SUCCESS;
    }
    if (target->post == NULL) {
        target->post = calloc(1U, sizeof(*target->post));
        if (target->post == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    struct graphics_post *post = target->post;
    const sulfur_post_process *settings = &target->post_settings;
    sulfur_graphics_target *capture = target->transmission_target;
    VkDevice device = target->context->device->logical;
    sulfur_status status = graphics_post_layout(target, post);
    post->occlusion_frame = status == SULFUR_STATUS_SUCCESS && settings->ambient_occlusion.enabled &&
        target->post_projection_valid;
    post->bloom_frame = settings->bloom.enabled && settings->bloom.intensity > 0.f;
    post->lut_frame = settings->color.enabled && target->post_lut != NULL && settings->color.lut_strength > 0.f;
    if (status == SULFUR_STATUS_SUCCESS && post->occlusion_frame) {
        status = graphics_prepare_depth_copy(capture);
        if (status == SULFUR_STATUS_SUCCESS && post->occlusion_pass == VK_NULL_HANDLE) {
            status = graphics_post_render_pass(device, VK_FORMAT_R8_UNORM, &post->occlusion_pass);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = graphics_post_images(target, post->occlusion, &post->occlusion_extent, target->extent,
                VK_FORMAT_R8_UNORM, post->occlusion_pass);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = graphics_post_pipeline(target, post->occlusion_pass, &post->occlusion_pipeline);
        }
    } else if (status == SULFUR_STATUS_SUCCESS) {
        graphics_post_release_images(target, post->occlusion);
    }
    if (status == SULFUR_STATUS_SUCCESS && post->bloom_frame) {
        const VkExtent2D half = {(target->extent.width + 1U) / 2U, (target->extent.height + 1U) / 2U};
        if (post->bloom_pass == VK_NULL_HANDLE) {
            status = graphics_post_render_pass(device, VK_FORMAT_R16G16B16A16_SFLOAT, &post->bloom_pass);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = graphics_post_images(target, post->bloom, &post->bloom_extent, half,
                VK_FORMAT_R16G16B16A16_SFLOAT, post->bloom_pass);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = graphics_post_pipeline(target, post->bloom_pass, &post->bloom_pipeline);
        }
    } else if (status == SULFUR_STATUS_SUCCESS) {
        graphics_post_release_images(target, post->bloom);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = graphics_post_pipeline(target, target->render_pass, &post->final_pipeline);
    }
    VkImageView lut_view = VK_NULL_HANDLE;
    uint32_t lut_levels = 0U;
    if (status == SULFUR_STATUS_SUCCESS && post->lut_frame) {
        status = graphics_sampled_material_view(target->post_lut, true, &lut_view, &lut_levels);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const VkImageView color = capture->offscreen_texture->view;
    const VkImageView depth = post->occlusion_frame ? capture->soft_depth_view : color;
    const VkImageView occlusion[2] = {
        post->occlusion_frame ? post->occlusion[0].view : color, post->occlusion_frame ? post->occlusion[1].view : color,
    };
    const VkImageView bloom[2] = {
        post->bloom_frame ? post->bloom[0].view : color, post->bloom_frame ? post->bloom[1].view : color,
    };
    const VkImageView views[GRAPHICS_POST_SET_COUNT][5] = {
        [GRAPHICS_POST_SET_OCCLUSION] = {color, depth, color, color, color},
        [GRAPHICS_POST_SET_OCCLUSION_H] = {color, depth, occlusion[0], color, color},
        [GRAPHICS_POST_SET_OCCLUSION_V] = {color, depth, occlusion[1], color, color},
        [GRAPHICS_POST_SET_BRIGHT] = {color, depth, color, color, color},
        [GRAPHICS_POST_SET_BLOOM_H] = {color, depth, color, bloom[0], color},
        [GRAPHICS_POST_SET_BLOOM_V] = {color, depth, color, bloom[1], color},
        [GRAPHICS_POST_SET_FINAL] = {color, depth, occlusion[0], bloom[0], post->lut_frame ? lut_view : color},
    };
    VkDescriptorImageInfo images[GRAPHICS_POST_SET_COUNT][5];
    VkWriteDescriptorSet writes[GRAPHICS_POST_SET_COUNT];
    for (uint32_t i = 0U; i < GRAPHICS_POST_SET_COUNT; ++i) {
        for (uint32_t j = 0U; j < 5U; ++j) {
            images[i][j] = (VkDescriptorImageInfo){
                .sampler = j == 1U ? post->nearest : post->linear, .imageView = views[i][j],
                .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            };
        }
        writes[i] = (VkWriteDescriptorSet){
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = post->sets[i], .dstBinding = 0U,
            .descriptorCount = 5U, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .pImageInfo = images[i],
        };
    }
    vkUpdateDescriptorSets(device, GRAPHICS_POST_SET_COUNT, writes, 0U, NULL);
    return SULFUR_STATUS_SUCCESS;
}

static void graphics_post_pass(sulfur_graphics_target *target, VkRenderPass pass, VkFramebuffer framebuffer,
    VkExtent2D extent, VkPipeline pipeline, uint32_t set, const struct graphics_post_push *push)
{
    const VkCommandBuffer command = target->command_buffer;
    const struct graphics_post *post = target->post;
    if (pass != VK_NULL_HANDLE) {
        const VkRenderPassBeginInfo begin = {
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass, .framebuffer = framebuffer,
            .renderArea = {.extent = extent},
        };
        vkCmdBeginRenderPass(command, &begin, VK_SUBPASS_CONTENTS_INLINE);
    }
    const VkViewport viewport = {0.f, 0.f, (float)extent.width, (float)extent.height, 0.f, 1.f};
    const VkRect2D scissor = {.extent = extent};
    vkCmdSetViewport(command, 0U, 1U, &viewport);
    vkCmdSetScissor(command, 0U, 1U, &scissor);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, post->layout, 0U, 1U, &post->sets[set],
        0U, NULL);
    vkCmdPushConstants(command, post->layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0U, sizeof(*push), push);
    vkCmdDraw(command, 3U, 1U, 0U, 0U);
    if (pass != VK_NULL_HANDLE) {
        vkCmdEndRenderPass(command);
    }
}

static struct graphics_post_push graphics_post_base(const sulfur_graphics_target *target, VkExtent2D pass)
{
    const sulfur_graphics_target *capture = target->transmission_target;
    struct graphics_post_push push = {
        .mapping = {(float)capture->transmission_padding[0], (float)capture->transmission_padding[1],
            capture->transmission_projection_scale > 0.f ? capture->transmission_projection_scale : 1.f, 0.f},
        .frame = {(float)pass.width, (float)pass.height, (float)target->extent.width, (float)target->extent.height},
    };
    graphics_frame_output(target, &push.exposure_ev, &push.tone_map);
    return push;
}

/* Records the occlusion and bloom passes between the scene capture and the target's own pass. */
static void graphics_record_post(sulfur_graphics_target *target)
{
    struct graphics_post *post = target->post;
    const sulfur_post_process *settings = &target->post_settings;
    if (post->occlusion_frame) {
        const sulfur_ambient_occlusion *ao = &settings->ambient_occlusion;
        sulfur_mat4f inverse = sulfur_mat4f_identity();
        const sulfur_mat4f projection = target->post_projection;
        bool perspective = projection.m[12] != 0.f || projection.m[13] != 0.f || projection.m[14] != 0.f;
        if (sulfur_mat4f_inverse(projection, &inverse) != SULFUR_STATUS_SUCCESS) {
            post->occlusion_frame = false;
        }
        struct graphics_post_push push = graphics_post_base(target, target->extent);
        memcpy(push.matrix, inverse.m, sizeof(push.matrix));
        if (post->occlusion_frame) {
            push.mode = 0U | (ao->samples << 8U);
            push.flags = perspective ? 1U : 0U;
            push.params[0] = ao->radius;
            push.params[1] = ao->intensity;
            push.params[2] = ao->bias;
            push.params[3] = fabsf(projection.m[5]) * .5f * (float)target->extent.height;
            graphics_post_pass(target, post->occlusion_pass, post->occlusion[0].framebuffer, target->extent,
                post->occlusion_pipeline, GRAPHICS_POST_SET_OCCLUSION, &push);
            push.mode = 1U;
            push.flags = ao->depth_aware_filter ? 4U : 0U;
            push.params[2] = 2.f;
            push.params[3] = ao->radius;
            push.params[0] = 1.f;
            push.params[1] = 0.f;
            graphics_post_pass(target, post->occlusion_pass, post->occlusion[1].framebuffer, target->extent,
                post->occlusion_pipeline, GRAPHICS_POST_SET_OCCLUSION_H, &push);
            push.params[0] = 0.f;
            push.params[1] = 1.f;
            graphics_post_pass(target, post->occlusion_pass, post->occlusion[0].framebuffer, target->extent,
                post->occlusion_pipeline, GRAPHICS_POST_SET_OCCLUSION_V, &push);
        }
    }
    if (post->bloom_frame) {
        const sulfur_bloom *bloom = &settings->bloom;
        struct graphics_post_push push = graphics_post_base(target, post->bloom_extent);
        push.mode = 2U;
        push.params[0] = bloom->threshold;
        push.params[1] = bloom->knee;
        graphics_post_pass(target, post->bloom_pass, post->bloom[0].framebuffer, post->bloom_extent,
            post->bloom_pipeline, GRAPHICS_POST_SET_BRIGHT, &push);
        push.mode = 1U;
        push.flags = 2U;
        push.params[2] = bloom->spread;
        for (uint32_t i = 0U; i < bloom->passes; ++i) {
            const float stride = (float)(1U << i);
            push.params[0] = stride;
            push.params[1] = 0.f;
            graphics_post_pass(target, post->bloom_pass, post->bloom[1].framebuffer, post->bloom_extent,
                post->bloom_pipeline, GRAPHICS_POST_SET_BLOOM_H, &push);
            push.params[0] = 0.f;
            push.params[1] = stride;
            graphics_post_pass(target, post->bloom_pass, post->bloom[0].framebuffer, post->bloom_extent,
                post->bloom_pipeline, GRAPHICS_POST_SET_BLOOM_V, &push);
        }
    }
}

static void graphics_record_post_final(sulfur_graphics_target *target, uint32_t srgb)
{
    const struct graphics_post *post = target->post;
    const sulfur_post_process *settings = &target->post_settings;
    struct graphics_post_push push = graphics_post_base(target, target->extent);
    push.mode = 3U;
    push.flags = (srgb == 1U ? 1U : 0U) | (post->occlusion_frame ? 2U : 0U) | (post->bloom_frame ? 4U : 0U) |
        (post->lut_frame ? 8U : 0U) | (settings->color.enabled ? 16U : 0U) | (srgb == 2U ? 32U : 0U);
    push.matrix[0] = settings->color.tint.x;
    push.matrix[1] = settings->color.tint.y;
    push.matrix[2] = settings->color.tint.z;
    push.matrix[4] = settings->bloom.intensity;
    push.params[0] = settings->color.contrast;
    push.params[1] = settings->color.saturation;
    push.params[2] = settings->color.brightness;
    push.params[3] = settings->color.lut_strength;
    graphics_post_pass(target, VK_NULL_HANDLE, VK_NULL_HANDLE, target->extent, post->final_pipeline,
        GRAPHICS_POST_SET_FINAL, &push);
}

sulfur_status sulfur_graphics_target_set_post_process(sulfur_graphics_target *target,
    const sulfur_post_process *post, sulfur_graphics_texture *grading_lut)
{
    if (target == NULL || target->shadow_atlas ||
        (grading_lut != NULL && (grading_lut->context != target->context || grading_lut->shadow ||
         grading_lut->owner_target != NULL || grading_lut->release_pending ||
         grading_lut->frame_references == UINT32_MAX))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_post_process settings = post != NULL ? *post : sulfur_post_process_default();
    sulfur_status status = sulfur_post_process_validate(&settings);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (grading_lut != NULL && (grading_lut->width != grading_lut->height * grading_lut->height ||
        grading_lut->height < 2U || grading_lut->height > 256U)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (settings.ambient_occlusion.enabled && target->depth_image != VK_NULL_HANDLE) {
        VkFormatProperties properties;
        vkGetPhysicalDeviceFormatProperties(target->context->device->physical, target->depth_format, &properties);
        if (!target->depth_copyable || (properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) == 0U) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
    }
    if (grading_lut != NULL) {
        ++grading_lut->frame_references;
    }
    if (target->post_lut != NULL) {
        graphics_release_texture_reference(target->post_lut);
    }
    target->post_lut = grading_lut;
    target->post_settings = settings;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_target_get_post_process(const sulfur_graphics_target *target,
    sulfur_post_process *post, sulfur_graphics_texture **grading_lut)
{
    if (target == NULL || post == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *post = target->post_settings.ambient_occlusion.samples != 0U ? target->post_settings :
        sulfur_post_process_default();
    if (grading_lut != NULL) {
        *grading_lut = target->post_lut;
    }
    return SULFUR_STATUS_SUCCESS;
}

static void graphics_present_optical_frame(sulfur_graphics_target *target, uint32_t srgb)
{
    sulfur_graphics_texture *image = target->transmission_target->offscreen_texture;
    struct sulfur_graphics_draw draw = {
        .texture = image, .texture2 = image, .composite_mode = 23U, .composite_replace = true,
        .filter = SULFUR_GRAPHICS_FILTER_LINEAR, .filter2 = SULFUR_GRAPHICS_FILTER_LINEAR,
        .composite_rect = {target->transmission_target->transmission_projection_scale, 0.f,
            (float)target->extent.width, (float)target->extent.height},
        .clip = {0.f, 0.f, (float)target->extent.width, (float)target->extent.height},
        .composite_extra = {0.f, 0.f, (float)target->transmission_target->transmission_padding[0],
            (float)target->transmission_target->transmission_padding[1]},
    };
    for (size_t i = 0U; i < target->draw_count; ++i) {
        if (target->draws[i].transmission) {
            const float *settings = target->aux[target->draws[i].aux_offset + 4U].v;
            draw.composite_extra[0] = settings[2];
            draw.composite_extra[1] = settings[3];
            break;
        }
    }
    graphics_record_composite(target, &draw, srgb);
}

static sulfur_status graphics_present_frame(sulfur_graphics_target *target, bool *submitted, bool *presented)
{
    if (target == NULL || !target->frame_active) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (target->active_pane != NULL || target->state_count != 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_status shader_status = sulfur_graphics_flush_shader_work(target->context);
    if (shader_status != SULFUR_STATUS_SUCCESS) {
        return shader_status;
    }
    target->frame_active = false;
    if (target->width == 0U || target->height == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (!target->shadow_atlas && target->primitive_count == 0U && target->draw_count == 0U &&
        target->pane_segment_count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (target->failure_status != SULFUR_STATUS_SUCCESS) {
        return target->failure_status;
    }
    sulfur_device *sulfur = target->context->device;
    VkDevice device = sulfur->logical;
    VkResult result = sulfur_device_wait_fences(target->context->device, 1U, &target->fence, VK_TRUE, UINT64_MAX);
    if (result != VK_SUCCESS) {
        target->failure_status = sulfur_vk_status(result);
        return sulfur_vk_status(result);
    }
    graphics_reclaim_in_flight(target);
    if (!target->offscreen) {
        if (target->acquire_pending) {
            result = sulfur_device_wait_fences(target->context->device, 1U, &target->acquire_fence, VK_TRUE, UINT64_MAX);
            if (result == VK_SUCCESS) {
                result = vkResetFences(device, 1U, &target->acquire_fence);
            }
            if (result != VK_SUCCESS) {
                return sulfur_vk_status(result);
            }
            target->acquire_pending = false;
        }
        uint32_t scaled_width = sulfur_graphics_scaled_extent(target->width, target->scale);
        uint32_t scaled_height = sulfur_graphics_scaled_extent(target->height, target->scale);
        if (target->suspended || target->recreate_swapchain || target->swapchain == VK_NULL_HANDLE ||
            target->presentation_preference != target->applied_presentation_preference ||
            target->extent.width != scaled_width ||
            target->extent.height != scaled_height) {
            sulfur_status status = graphics_make_swapchain(target);
            if (status != SULFUR_STATUS_SUCCESS) {
                target->failure_status = status;
                return status;
            }
            if (target->suspended) {
                return SULFUR_STATUS_SUCCESS;
            }
        }
        if (sulfur->present_fences) {
            result = graphics_reclaim_retired(target, false, false);
            if (result != VK_SUCCESS) {
                return sulfur_vk_status(result);
            }
        }
    } else {
        uint32_t scaled_width = sulfur_graphics_scaled_extent(target->width, target->scale);
        uint32_t scaled_height = sulfur_graphics_scaled_extent(target->height, target->scale);
        if (target->offscreen_texture == NULL || target->framebuffers == NULL ||
            target->extent.width != scaled_width ||
            target->extent.height != scaled_height) {
            sulfur_status status = sulfur_graphics_target_resize(
                target, scaled_width, scaled_height);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    sulfur_status status = graphics_prepare_packed_maps(target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    uint64_t primitive_size = target->primitive_count * sizeof(*target->primitives);
    uint64_t edge_size = target->edge_count * sizeof(*target->edges);
    uint64_t aux_size = target->aux_count * sizeof(*target->aux);
    if (primitive_size > sulfur->info->limits.max_storage_buffer_range ||
        edge_size > sulfur->info->limits.max_storage_buffer_range ||
        aux_size > sulfur->info->limits.max_storage_buffer_range) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    status = graphics_buffer(target, &target->primitives_buffer,
                                           primitive_size == 0U ?
                                               sizeof(*target->primitives) : primitive_size);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = graphics_buffer(target, &target->edges_buffer,
                                 edge_size == 0U ? 16U : edge_size);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = graphics_buffer(target, &target->aux_buffer,
                                 aux_size == 0U ? 16U : aux_size);
    }
    if (status == SULFUR_STATUS_SUCCESS && primitive_size != 0U) {
        status = sulfur_buffer_write(target->primitives_buffer, 0U, target->primitives,
                                     primitive_size);
    }
    if (status == SULFUR_STATUS_SUCCESS && edge_size != 0U) {
        status = sulfur_buffer_write(target->edges_buffer, 0U, target->edges, edge_size);
    }
    if (status == SULFUR_STATUS_SUCCESS && aux_size != 0U) {
        status = sulfur_buffer_write(target->aux_buffer, 0U, target->aux, aux_size);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const VkDescriptorBufferInfo buffer_infos[3] = {
        {.buffer = target->primitives_buffer->handle,
         .range = primitive_size == 0U ? sizeof(*target->primitives) : primitive_size},
        {.buffer = target->edges_buffer->handle,
         .range = edge_size == 0U ? 16U : edge_size},
        {.buffer = target->aux_buffer->handle,
         .range = aux_size == 0U ? 16U : aux_size},
    };
    const VkWriteDescriptorSet writes[3] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = target->descriptor_set,
         .dstBinding = 0U, .descriptorCount = 1U,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .pBufferInfo = &buffer_infos[0]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = target->descriptor_set,
         .dstBinding = 1U, .descriptorCount = 1U,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .pBufferInfo = &buffer_infos[1]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = target->descriptor_set,
         .dstBinding = 2U, .descriptorCount = 1U,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
         .pBufferInfo = &buffer_infos[2]},
    };
    vkUpdateDescriptorSets(device, 3U, writes, 0U, NULL);
    status = graphics_prepare_frame_materials(target, writes);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    uint32_t image_index = 0U;
    if (!target->offscreen) {
        result = vkAcquireNextImageKHR(device, target->swapchain, 16000000U,
                                       target->acquired, target->acquire_fence, &image_index);
        graphics_trace_wsi(target, "acquire", image_index, result);
        if (result == VK_ERROR_OUT_OF_DATE_KHR) {
            status = graphics_make_swapchain(target);
            if (status != SULFUR_STATUS_SUCCESS) {
                target->failure_status = status;
                return status;
            }
            if (target->suspended) {
                return SULFUR_STATUS_SUCCESS;
            }
            status = graphics_prepare_frame_materials(target, writes);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            result = vkAcquireNextImageKHR(device, target->swapchain, 16000000U,
                                           target->acquired, target->acquire_fence, &image_index);
            graphics_trace_wsi(target, "acquire", image_index, result);
            if (result == VK_ERROR_OUT_OF_DATE_KHR) {
                target->recreate_swapchain = true;
                return SULFUR_STATUS_SUCCESS;
            }
        }
        if (result == VK_TIMEOUT || result == VK_NOT_READY) {
            return SULFUR_STATUS_SUCCESS;
        }
        if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
            return sulfur_vk_status(result);
        }
        target->acquire_pending = true;
        target->recreate_swapchain = result == VK_SUBOPTIMAL_KHR;
        if (target->presented[image_index] && target->present_fences != NULL) {
            VkFence ready = target->present_fences[image_index];
            result = sulfur_device_wait_fences(sulfur, 1U, &ready, VK_TRUE, UINT64_MAX);
            if (result != VK_SUCCESS) {
                target->failure_status = sulfur_vk_status(result);
                return target->failure_status;
            }
            result = vkResetFences(device, 1U, &ready);
            if (result != VK_SUCCESS) {
                target->failure_status = sulfur_vk_status(result);
                return target->failure_status;
            }
            target->presented[image_index] = false;
        } else if (!sulfur->present_fences && target->retired != NULL && target->presented[image_index]) {
            result = sulfur_device_wait_fences(target->context->device, 1U, &target->acquire_fence, VK_TRUE, UINT64_MAX);
            if (result != VK_SUCCESS) {
                return sulfur_vk_status(result);
            }
            result = graphics_reclaim_retired(target, false, false);
            if (result != VK_SUCCESS) {
                return sulfur_vk_status(result);
            }
        }
    }
    VkAccessFlags shared_access = 0U;
    for (size_t i = 0U; i < target->draw_count; ++i) {
        const struct sulfur_graphics_draw *draw = &target->draws[i];
        if (draw->native_record != NULL) {
            continue;
        }
        if (draw->geometry != NULL && draw->geometry->shared_buffers) {
            const sulfur_graphics_geometry *geometry = draw->geometry;
            if (geometry->vertices->mapping != NULL ||
                (geometry->indices != NULL && geometry->indices->mapping != NULL) ||
                (geometry->indirect != NULL && geometry->indirect->mapping != NULL)) {
                return SULFUR_STATUS_RESOURCE_BUSY;
            }
            shared_access |= VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
            if (geometry->indices != NULL) {
                shared_access |= VK_ACCESS_INDEX_READ_BIT;
            }
            if (geometry->indirect != NULL) {
                shared_access |= VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
            }
        }
        if (draw->shader != NULL && draw->shader->buffer_count != 0U) {
            for (uint32_t b = 0; b < draw->shader->buffer_count; ++b) {
                if (draw->shader->buffers[b]->mapping != NULL) {
                    return SULFUR_STATUS_RESOURCE_BUSY;
                }
            }
            shared_access |= VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT;
        }
        sulfur_graphics_target *color_target = target->linear_optical_frame ? target->transmission_target : target;
        sulfur_status pipeline_status = draw->shader != NULL ? graphics_prepare_shader(color_target, draw) :
            draw->composite_mode != 0U ? graphics_make_composite_pipelines(color_target) :
            graphics_make_geometry_pipelines(color_target, geometry_pipeline(draw),
                draw->topology, draw->pipeline_state, draw->geometry->has_normals);
        if (pipeline_status == SULFUR_STATUS_SUCCESS && target->linear_optical_frame && target->optical_visibility != NULL &&
            draw->use_material && (draw->transmission || draw->blended_material)) {
            const enum sulfur_graphics_geometry_pipeline variant = geometry_pipeline(draw);
            pipeline_status = graphics_make_geometry_pipelines(target->optical_visibility, variant,
                draw->topology, draw->pipeline_state | 3U, draw->geometry->has_normals);
            if (pipeline_status == SULFUR_STATUS_SUCCESS) {
                pipeline_status = graphics_make_geometry_pipelines(target->transmission_target, variant,
                    draw->topology, draw->pipeline_state & ~2U, draw->geometry->has_normals);
            }
        }
        if (pipeline_status != SULFUR_STATUS_SUCCESS) {
            return pipeline_status;
        }
    }
    result = vkResetCommandBuffer(target->command_buffer, 0U);
    if (result != VK_SUCCESS) {
        target->failure_status = sulfur_vk_status(result);
        return sulfur_vk_status(result);
    }
    const VkCommandBufferBeginInfo begin = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    result = vkBeginCommandBuffer(target->command_buffer, &begin);
    if (result != VK_SUCCESS) {
        target->failure_status = sulfur_vk_status(result);
        return sulfur_vk_status(result);
    }
    if (shared_access != 0U) {
        const VkMemoryBarrier shared = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = shared_access};
        VkPipelineStageFlags stages = 0U;
        if ((shared_access & (VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT)) != 0U) {
            stages |= VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
        }
        if ((shared_access & VK_ACCESS_INDIRECT_COMMAND_READ_BIT) != 0U) {
            stages |= VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT;
        }
        if ((shared_access & (VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT)) != 0U) {
            stages |= VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        }
        vkCmdPipelineBarrier(target->command_buffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, stages,
            0U, 1U, &shared, 0U, NULL, 0U, NULL);
    }
    graphics_record_packed_maps(target);
    const VkClearValue clear[2] = {
        {.color = {{0.0f, 0.0f, 0.0f, 0.0f}}},
        {.depthStencil = {1.0f, 0U}},
    };
    target->soft_image_index = image_index;
    target->soft_depth_current = false;
    if (target->linear_optical_frame) {
        target->transmission_target->soft_depth_current = false;
    }
    const VkRenderPassBeginInfo render = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = target->soft_frame && !target->linear_optical_frame ? target->transmission_render_pass :
            target->render_pass,
        .framebuffer = target->framebuffers[image_index],
        .renderArea = {.extent = target->extent},
        .clearValueCount = target->shadow_atlas ? 0U : 2U,
        .pClearValues = clear,
    };
    if (target->shadow_atlas && !target->offscreen_texture->initialized) {
        const VkImageMemoryBarrier barrier = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = target->depth_image, .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0U, 1U, 0U, 1U},
        };
        const VkPipelineStageFlags tests = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        vkCmdPipelineBarrier(target->command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, tests,
            0U, 0U, NULL, 0U, NULL, 1U, &barrier);
    }
    if (target->linear_optical_frame) {
        sulfur_graphics_target *capture = target->transmission_target;
        const VkCommandBuffer previous = capture->command_buffer;
        capture->command_buffer = target->command_buffer;
        capture->optical_source = target;
        graphics_begin_transmission_pass(capture, false);
        const VkViewport view = {
            .width = (float)capture->extent.width, .height = (float)capture->extent.height, .maxDepth = 1.f,
        };
        vkCmdSetViewport(capture->command_buffer, 0U, 1U, &view);
        status = graphics_record_color_ranges(capture, target, capture->format == VK_FORMAT_R16G16B16A16_SFLOAT ? 3U : 2U);
        if (status == SULFUR_STATUS_SUCCESS) {
            vkCmdEndRenderPass(capture->command_buffer);
            if (target->post_frame && target->post->occlusion_frame) {
                graphics_copy_scene_depth(capture);
            }
        }
        capture->optical_source = NULL;
        capture->command_buffer = previous;
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (target->post_frame) {
            graphics_record_post(target);
        }
    }
    vkCmdBeginRenderPass(target->command_buffer, &render, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport viewport = {
        .x = 0.0f, .y = 0.0f,
        .width = (float)target->extent.width,
        .height = (float)target->extent.height,
        .minDepth = 0.0f, .maxDepth = 1.0f,
    };
    const VkRect2D scissor = {.extent = target->extent};
    if (target->shadow_atlas) {
        const VkClearAttachment clear_depth = {
            .aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT, .clearValue = {.depthStencil = {1.f, 0U}},
        };
        if (!target->offscreen_texture->initialized) {
            const VkClearRect clear_atlas = {.rect = scissor, .layerCount = 1U};
            vkCmdClearAttachments(target->command_buffer, 1U, &clear_depth, 1U, &clear_atlas);
        }
        for (size_t i = 0U; i < target->shadow_update_count; ++i) {
            const struct sulfur_graphics_shadow_region *region = &target->shadow_updates[i];
            if (!region->dirty) {
                continue;
            }
            const sulfur_graphics_image_region bounds = region->view.region;
            const VkRect2D rect = {{(int32_t)bounds.x, (int32_t)bounds.y}, {bounds.width, bounds.height}};
            const VkClearRect clear_view = {.rect = rect, .layerCount = 1U};
            if (target->offscreen_texture->initialized) {
                vkCmdClearAttachments(target->command_buffer, 1U, &clear_depth, 1U, &clear_view);
            }
            const VkViewport view = {(float)bounds.x, (float)bounds.y,
                (float)bounds.width, (float)bounds.height, 0.f, 1.f};
            vkCmdSetViewport(target->command_buffer, 0U, 1U, &view);
            vkCmdSetScissor(target->command_buffer, 0U, 1U, &rect);
            for (size_t j = region->first_draw; j < region->end_draw; ++j) {
                graphics_record_geometry(target, &target->draws[j], 1U);
            }
        }
    } else {
        vkCmdSetViewport(target->command_buffer, 0U, 1U, &viewport);
        vkCmdSetScissor(target->command_buffer, 0U, 1U, &scissor);
        uint32_t srgb = target->format == VK_FORMAT_R32G32B32A32_SFLOAT ? 2U :
            (target->format == VK_FORMAT_B8G8R8A8_SRGB ||
             target->format == VK_FORMAT_R8G8B8A8_SRGB ? 1U : 0U);
        if (target->linear_optical_frame && target->post_frame) {
            graphics_record_post_final(target, srgb);
        } else if (target->linear_optical_frame) {
            graphics_present_optical_frame(target, srgb);
        } else {
            status = graphics_record_color_ranges(target, target, srgb);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    vkCmdEndRenderPass(target->command_buffer);
    result = vkEndCommandBuffer(target->command_buffer);
    if (result != VK_SUCCESS) {
        target->failure_status = sulfur_vk_status(result);
        return sulfur_vk_status(result);
    }
    result = vkResetFences(device, 1U, &target->fence);
    if (result != VK_SUCCESS) {
        target->failure_status = sulfur_vk_status(result);
        return sulfur_vk_status(result);
    }
    target->fence_submitted = false;
    if (target->offscreen) {
        const VkSubmitInfo submit = {
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .commandBufferCount = 1U,
            .pCommandBuffers = &target->command_buffer,
        };
        result = sulfur_device_queue_submit(sulfur, 1U, &submit, target->fence);
        if (result != VK_SUCCESS) {
            target->failure_status = sulfur_vk_status(result);
            return sulfur_vk_status(result);
        }
        *submitted = true;
        target->fence_submitted = true;
        target->offscreen_texture->initialized = true;
        target->offscreen_texture->revision = ++target->context->resource_revision;
        graphics_texture_invalidate(target->offscreen_texture);
        return SULFUR_STATUS_SUCCESS;
    }
    const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    const VkSubmitInfo submit = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .waitSemaphoreCount = 1U,
        .pWaitSemaphores = &target->acquired,
        .pWaitDstStageMask = &wait_stage,
        .commandBufferCount = 1U,
        .pCommandBuffers = &target->command_buffer,
        .signalSemaphoreCount = 1U,
        .pSignalSemaphores = &target->rendered[image_index],
    };
    result = sulfur_device_queue_submit(sulfur, 1U, &submit, target->fence);
    if (result != VK_SUCCESS) {
        target->failure_status = sulfur_vk_status(result);
        return sulfur_vk_status(result);
    }
    *submitted = true;
    target->fence_submitted = true;
    ++target->submission_id;
    const VkSwapchainPresentFenceInfoKHR present_fence = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_KHR,
        .swapchainCount = 1U,
        .pFences = target->present_fences != NULL ? &target->present_fences[image_index] : NULL,
    };
    const VkPresentInfoKHR present = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .pNext = target->present_fences != NULL ? &present_fence : NULL,
        .waitSemaphoreCount = 1U,
        .pWaitSemaphores = &target->rendered[image_index],
        .swapchainCount = 1U,
        .pSwapchains = &target->swapchain,
        .pImageIndices = &image_index,
    };
    result = sulfur_device_queue_present(sulfur, &present);
    graphics_trace_wsi(target, "present", image_index, result);
    *presented = result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR;
    if (*presented ||
        (target->present_fences != NULL && (result == VK_ERROR_OUT_OF_DATE_KHR ||
         result == VK_ERROR_SURFACE_LOST_KHR || result == VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT))) {
        target->presented[image_index] = true;
    }
    target->recreate_swapchain |= result == VK_SUBOPTIMAL_KHR || result == VK_ERROR_OUT_OF_DATE_KHR;
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR &&
        result != VK_ERROR_OUT_OF_DATE_KHR) {
        target->failure_status = sulfur_vk_status(result);
    }
    return graphics_result(result);
}

sulfur_status sulfur_graphics_present_result(sulfur_graphics_target *target, bool *presented)
{
    *presented = false;
    if (target == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    bool submitted = false;
    sulfur_status status = graphics_present_frame(target, &submitted, presented);
    if (!target->frame_active && !submitted && target->acquire_pending &&
        status != SULFUR_STATUS_SUCCESS && target->failure_status == SULFUR_STATUS_SUCCESS) {
        target->failure_status = status;
    }
    if (!target->frame_active) {
        sulfur_graphics_release_draws_from(target, 0U);
        if (submitted) {
            target->in_flight_textures = target->deferred_textures;
            target->deferred_textures = NULL;
        } else {
            sulfur_graphics_target_reclaim_deferred(target, NULL);
        }
    }
    return status;
}

sulfur_status sulfur_graphics_present(sulfur_graphics_target *target)
{
    bool presented;
    return sulfur_graphics_present_result(target, &presented);
}

sulfur_status sulfur_graphics_end(sulfur_graphics_target *target)
{
    return sulfur_graphics_present(target);
}
