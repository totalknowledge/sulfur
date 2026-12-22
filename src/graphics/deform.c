#include "graphics/mesh_internal.h"
#include "scheduler/scheduler_internal.h"

#include "src/graphics/deform.inc"

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { DEFORMATION_SHAPE_PARAMETERS = 11 };

struct sulfur_graphics_mesh_deformer {
    sulfur_graphics_mesh *mesh;
    const sulfur_scene_mesh *source;
    sulfur_graphics_geometry geometry;
    sulfur_compute_program *program;
    sulfur_compute_pipeline *pipeline;
    sulfur_buffer *buffers[8];
    sulfur_mat4f *palette;
    sulfur_mat3f *normal_palette;
    sulfur_vec3f *positions;
    sulfur_vec3f *normals;
    sulfur_vec3f *tangents;
    float *packed;
    sulfur_scheduler_resident_policy execution;
    uint32_t gpu_threshold;
    uint32_t stride;
    uint32_t shape_count;
    uint32_t joint_count;
    uint64_t morph_position_revision;
    const sulfur_scene_instance *morph_position_instance;
    uint32_t morph_position_node;
    bool ready;
    bool has_tangents;
};

static sulfur_status make_buffer(sulfur_device *device, uint64_t bytes, uint32_t usage, sulfur_buffer **buffer)
{
    const sulfur_buffer_description desc = {.size = bytes != 0U ? bytes : sizeof(float), .usage = usage,
        .preference = SULFUR_MEMORY_HOST, .required = {.host_visible = true}, .preferred = {.host_coherent = true}};
    return sulfur_buffer_create_on_device(device, &desc, buffer);
}

static void drop_gpu(sulfur_graphics_mesh_deformer *deformer)
{
    if (deformer->pipeline != NULL) (void)sulfur_compute_pipeline_destroy(deformer->pipeline);
    if (deformer->program != NULL) (void)sulfur_compute_program_destroy(deformer->program);
    deformer->pipeline = NULL;
    deformer->program = NULL;
    for (unsigned i = 1U; i < 6U; ++i) {
        if (i == 3U) continue;
        sulfur_buffer_destroy(deformer->buffers[i]);
        deformer->buffers[i] = NULL;
    }
    free(deformer->normal_palette);
    free(deformer->palette);
    deformer->normal_palette = NULL;
    deformer->palette = NULL;
    deformer->morph_position_revision = 0;
}

static sulfur_status validate_skin(const sulfur_scene_skin *skin, uint32_t count)
{
    if (skin == NULL || skin->joint_count == 0U) return SULFUR_STATUS_SUCCESS;
    if (skin->first_influence == NULL || (skin->influence_count != 0U && skin->influences == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t i = 0U; i < count; ++i) {
        const uint32_t first = skin->first_influence[i], last = skin->first_influence[i + 1U];
        if (first > last || last > skin->influence_count) return SULFUR_STATUS_INVALID_ARGUMENT;
        float total = 0.f;
        for (uint32_t j = first; j < last; ++j) {
            const sulfur_skin_influence influence = skin->influences[j];
            if (influence.joint >= skin->joint_count || !isfinite(influence.weight) || influence.weight < 0.f) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            total += influence.weight;
        }
        if (first != last && (!isfinite(total) || total <= 0.f)) return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_mesh_deformer_create(sulfur_graphics_mesh *mesh,
    const sulfur_scene_mesh *source, uint32_t threshold, sulfur_graphics_mesh_deformer **out)
{
    if (out == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *out = NULL;
    if (mesh == NULL || source == NULL || source->geometry.vertex_count != mesh->geometry->vertex_count ||
        source->geometry.positions == NULL || (source->geometry.normals != NULL) != mesh->geometry->has_normals ||
        (source->morph_count != 0U && source->morphs == NULL) || mesh->deformers == UINT32_MAX ||
        mesh->context->geometry_count == UINT32_MAX) return SULFUR_STATUS_INVALID_ARGUMENT;
    const uint32_t count = source->geometry.vertex_count;
    sulfur_status status = validate_skin(source->skin, count);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    uint32_t shapes = 0U;
    for (uint32_t c = 0U; c < source->morph_count; ++c) {
        const sulfur_scene_morph *morph = &source->morphs[c];
        if (morph->shape_count > UINT32_MAX - shapes || (morph->shape_count != 0U && morph->shapes == NULL)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        shapes += morph->shape_count;
    }
    sulfur_graphics_mesh_deformer *deformer = calloc(1U, sizeof(*deformer));
    if (deformer == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    deformer->mesh = mesh;
    deformer->source = source;
    deformer->geometry = *mesh->geometry;
    deformer->geometry.frame_references = 0U;
    deformer->geometry.vertices = NULL;
    deformer->geometry.vertex_offset = 0U;
    deformer->has_tangents = source->tangents != NULL;
    if (!deformer->has_tangents) deformer->geometry.tangent_offset = 0;
    deformer->stride = mesh->geometry->has_normals ? SULFUR_GRAPHICS_VERTEX_STRIDE : SULFUR_GRAPHICS_VERTEX_STRIDE_WITHOUT_NORMALS;
    deformer->gpu_threshold = threshold;
    deformer->shape_count = shapes;
    deformer->joint_count = source->skin != NULL ? source->skin->joint_count : 0U;
    status = sulfur_graphics_buffer_create(mesh->context, &(sulfur_buffer_description){
        .size = (uint64_t)count * deformer->stride, .usage = SULFUR_BUFFER_VERTEX | SULFUR_BUFFER_STORAGE,
        .preference = SULFUR_MEMORY_HOST, .required = {.host_visible = true}, .preferred = {.host_coherent = true},
    }, &deformer->geometry.vertices);
    if (status == SULFUR_STATUS_SUCCESS && deformer->has_tangents) {
        status = make_buffer(mesh->context->device, (uint64_t)count * 3U * sizeof(float),
            SULFUR_BUFFER_STORAGE, &deformer->buffers[6]);
    }
    if (status == SULFUR_STATUS_SUCCESS && deformer->geometry.tangent_offset != 0) {
        sulfur_buffer *base = mesh->geometry->material_attributes;
        status = make_buffer(mesh->context->device, base->size, SULFUR_BUFFER_STORAGE, &deformer->buffers[7]);
        void *mapped = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_map(deformer->buffers[7], 0, base->size, SULFUR_MAP_WRITE, &mapped);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_buffer_read(base, 0, mapped, base->size);
            const sulfur_status unmap = sulfur_buffer_unmap(deformer->buffers[7]);
            if (status == SULFUR_STATUS_SUCCESS) status = unmap;
        }
        if (status == SULFUR_STATUS_SUCCESS) deformer->geometry.material_attributes = deformer->buffers[7];
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_buffer_destroy(deformer->buffers[7]);
        sulfur_buffer_destroy(deformer->buffers[6]);
        sulfur_buffer_destroy(deformer->geometry.vertices);
        free(deformer);
        return status;
    }
    deformer->buffers[0] = mesh->geometry->vertices;
    deformer->buffers[3] = deformer->geometry.vertices;
    ++mesh->context->geometry_count;
    ++mesh->deformers;
    *out = deformer;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status init_skin_buffer(sulfur_graphics_mesh_deformer *deformer)
{
    if (deformer->joint_count == 0U) return SULFUR_STATUS_SUCCESS;
    const sulfur_scene_skin *skin = deformer->source->skin;
    const size_t n = (size_t)deformer->geometry.vertex_count + 1U;
    void *mapped = NULL;
    sulfur_status status = sulfur_buffer_map(deformer->buffers[1], 0U, deformer->buffers[1]->size, SULFUR_MAP_WRITE, &mapped);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    uint32_t *data = mapped;
    memcpy(data, skin->first_influence, n * sizeof(*data));
    for (size_t j = 0U; j < skin->influence_count; ++j) {
        data[n + 2U * j] = skin->influences[j].joint;
        memcpy(&data[n + 2U * j + 1U], &skin->influences[j].weight, sizeof(float));
    }
    return sulfur_buffer_unmap(deformer->buffers[1]);
}

static sulfur_status init_shape_buffer(sulfur_graphics_mesh_deformer *deformer,const sulfur_scene_instance *instance,uint32_t node)
{
    if (deformer->shape_count == 0U && !deformer->has_tangents) return SULFUR_STATUS_SUCCESS;
    void *mapped = NULL;
    sulfur_status status = sulfur_buffer_map(deformer->buffers[4], 0U, deformer->buffers[4]->size, SULFUR_MAP_WRITE, &mapped);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    float *data = mapped;
    const sulfur_scene_mesh *mesh = deformer->source;
    const uint32_t count = mesh->geometry.vertex_count;
    for (uint32_t c = 0U; c < mesh->morph_count; ++c) {
        for (uint32_t s = 0U; s < mesh->morphs[c].shape_count; ++s) {
            const sulfur_morph_shape *shape = &mesh->morphs[c].shapes[s];
            const sulfur_vec3f *positions = instance != NULL ? sulfur_scene_instance_morph_positions(instance,node,c,s) : shape->positions;
            for (uint32_t i = 0U; i < count; ++i) {
                const sulfur_vec3f p = positions != NULL ? positions[i] : (sulfur_vec3f){0};
                const sulfur_vec3f n = shape->normals != NULL ? shape->normals[i] : (sulfur_vec3f){0};
                memcpy(data, (float[]){p.x,p.y,p.z,n.x,n.y,n.z}, 6U * sizeof(float));
                data += 6U;
            }
        }
    }
    if (deformer->has_tangents) {
        for (uint32_t i = 0U; i < count; ++i) {
            const sulfur_vec3f t = mesh->tangents[i];
            memcpy(data, (float[]){t.x,t.y,t.z}, 3U * sizeof(float));
            data += 3U;
        }
        for (uint32_t c = 0U; c < mesh->morph_count; ++c) {
            for (uint32_t s = 0U; s < mesh->morphs[c].shape_count; ++s) {
                const sulfur_vec3f *offsets = mesh->morphs[c].shapes[s].tangents;
                for (uint32_t i = 0U; i < count; ++i) {
                    const sulfur_vec3f t = offsets != NULL ? offsets[i] : (sulfur_vec3f){0};
                    memcpy(data, (float[]){t.x,t.y,t.z}, 3U * sizeof(float));
                    data += 3U;
                }
            }
        }
    }
    return sulfur_buffer_unmap(deformer->buffers[4]);
}

static sulfur_status prepare_gpu(sulfur_graphics_mesh_deformer *deformer)
{
    sulfur_device *device = deformer->mesh->context->device;
    bool compute = false;
    for (uint32_t i = 0U; i < device->info->queue_family_count; ++i) {
        const sulfur_queue_family family = device->info->queue_families[i];
        if (family.index == device->queue_family) compute = family.compute;
    }
    if (!compute) return SULFUR_STATUS_UNSUPPORTED;
    const uint64_t count = deformer->geometry.vertex_count;
    const uint64_t joints = deformer->joint_count;
    const uint64_t shapes = deformer->shape_count;
    const uint64_t delta_stride = shapes * 6U + (deformer->has_tangents ? (shapes + 1U) * 3U : 0U);
    if (delta_stride != 0U && count > UINT32_MAX / delta_stride) return SULFUR_STATUS_INVALID_RANGE;
    const uint64_t skin_entries = joints == 0U ? 0U : count + 1U + 2ULL * deformer->source->skin->influence_count;
    const uint64_t sizes[] = {0U, skin_entries * sizeof(uint32_t), joints * 21U * sizeof(float), 0U,
        delta_stride * count * sizeof(float), shapes * DEFORMATION_SHAPE_PARAMETERS * sizeof(float), 0U};
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(device->physical, &properties);
    if (deformer->geometry.vertices->size > properties.limits.maxStorageBufferRange ||
        (count + 63U) / 64U > properties.limits.maxComputeWorkGroupCount[0]) return SULFUR_STATUS_INVALID_RANGE;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (unsigned i = 1U; i < 6U && status == SULFUR_STATUS_SUCCESS; ++i) {
        if (i == 3U) continue;
        if (sizes[i] > properties.limits.maxStorageBufferRange) {
            status = SULFUR_STATUS_INVALID_RANGE;
        } else {
            status = make_buffer(device, sizes[i], SULFUR_BUFFER_STORAGE, &deformer->buffers[i]);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && deformer->buffers[6] == NULL) {
        status = make_buffer(device,0U,SULFUR_BUFFER_STORAGE,&deformer->buffers[6]);
    }
    if (status == SULFUR_STATUS_SUCCESS && deformer->buffers[7] == NULL) {
        status = make_buffer(device, 0, SULFUR_BUFFER_STORAGE, &deformer->buffers[7]);
    }
    if (status == SULFUR_STATUS_SUCCESS && deformer->buffers[6]->size > properties.limits.maxStorageBufferRange) {
        status = SULFUR_STATUS_INVALID_RANGE;
    }
    if (status == SULFUR_STATUS_SUCCESS) status = init_skin_buffer(deformer);
    if (status == SULFUR_STATUS_SUCCESS) status = init_shape_buffer(deformer,NULL,0);
    if (status == SULFUR_STATUS_SUCCESS && joints != 0U) {
        deformer->palette = calloc(joints, sizeof(*deformer->palette));
        deformer->normal_palette = calloc(joints, sizeof(*deformer->normal_palette));
        if (deformer->palette == NULL || deformer->normal_palette == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_compute_binding_description bindings[] = {
            {0,SULFUR_COMPUTE_STORAGE_BUFFER,SULFUR_COMPUTE_READ}, {1,SULFUR_COMPUTE_STORAGE_BUFFER,SULFUR_COMPUTE_READ},
            {2,SULFUR_COMPUTE_STORAGE_BUFFER,SULFUR_COMPUTE_READ}, {3,SULFUR_COMPUTE_STORAGE_BUFFER,SULFUR_COMPUTE_WRITE},
            {4,SULFUR_COMPUTE_STORAGE_BUFFER,SULFUR_COMPUTE_READ}, {5,SULFUR_COMPUTE_STORAGE_BUFFER,SULFUR_COMPUTE_READ},
            {6,SULFUR_COMPUTE_STORAGE_BUFFER,SULFUR_COMPUTE_WRITE},
            {7,SULFUR_COMPUTE_STORAGE_BUFFER,SULFUR_COMPUTE_WRITE},
        };
        const sulfur_compute_program_description desc = {.spirv = sulfur_graphics_deform_spirv,
            .spirv_size = sizeof(sulfur_graphics_deform_spirv), .entry_point = "main", .bindings = bindings,
            .binding_count = 8U, .push_constant_size = 7U * sizeof(uint32_t), .local_size = {64U,1U,1U}};
        status = sulfur_compute_program_create(&desc, &deformer->program);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_compute_prepare_on_device(deformer->program, device, &deformer->pipeline);
    }
    if (status != SULFUR_STATUS_SUCCESS) drop_gpu(deformer);
    return status;
}

static sulfur_status update_gpu_inputs(sulfur_graphics_mesh_deformer *deformer, const sulfur_scene_instance *instance, uint32_t node)
{
    const uint64_t revision = sulfur_scene_instance_morph_position_revision(instance,node);
    if (revision != deformer->morph_position_revision || (revision != 0 &&
        (instance != deformer->morph_position_instance || node != deformer->morph_position_node))) {
        const sulfur_status status = init_shape_buffer(deformer,instance,node);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        deformer->morph_position_revision = revision;
        deformer->morph_position_instance = instance;
        deformer->morph_position_node = node;
    }
    if (deformer->joint_count != 0U) {
        sulfur_status status = sulfur_scene_skin_palette(instance, node, deformer->palette, deformer->normal_palette, deformer->joint_count);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        void *mapped = NULL;
        status = sulfur_buffer_map(deformer->buffers[2], 0U, deformer->buffers[2]->size, SULFUR_MAP_WRITE, &mapped);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        float *data = mapped;
        for (uint32_t j = 0U; j < deformer->joint_count; ++j) {
            memcpy(data + 21U * j, deformer->palette[j].m, 12U * sizeof(float));
            memcpy(data + 21U * j + 12U, deformer->normal_palette[j].m, 9U * sizeof(float));
        }
        status = sulfur_buffer_unmap(deformer->buffers[2]);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    if (deformer->shape_count == 0U) return SULFUR_STATUS_SUCCESS;
    void *mapped = NULL;
    sulfur_status status = sulfur_buffer_map(deformer->buffers[5], 0U, deformer->buffers[5]->size, SULFUR_MAP_WRITE, &mapped);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    float *data = mapped;
    memset(data, 0, (size_t)deformer->shape_count * DEFORMATION_SHAPE_PARAMETERS * sizeof(float));
    for (uint32_t c = 0U; c < deformer->source->morph_count && status == SULFUR_STATUS_SUCCESS; ++c) {
        const sulfur_scene_morph *morph = &deformer->source->morphs[c];
        float weight, factors[2];
        uint32_t indices[2];
        status = sulfur_scene_instance_get_morph(instance, node, c, &weight);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_morph_sample(morph, weight, indices, factors);
        sulfur_mat3f transform;
        if (status == SULFUR_STATUS_SUCCESS && morph->joint_space && (indices[0] != UINT32_MAX || indices[1] != UINT32_MAX)) {
            status = sulfur_scene_morph_joint_transform(instance,node,morph->joint,&transform);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            for (unsigned i = 0U; i < 2U; ++i) {
                if (indices[i] == UINT32_MAX) continue;
                float *parameters = data + (size_t)indices[i]*DEFORMATION_SHAPE_PARAMETERS;
                parameters[0] = factors[i];
                if (morph->joint_space) {
                    parameters[1] = 1.f;
                    memcpy(parameters+2,transform.m,sizeof(transform.m));
                }
            }
        }
        data += (size_t)morph->shape_count*DEFORMATION_SHAPE_PARAMETERS;
    }
    const sulfur_status unmap = sulfur_buffer_unmap(deformer->buffers[5]);
    return status == SULFUR_STATUS_SUCCESS ? unmap : status;
}

static sulfur_status run_gpu(sulfur_graphics_mesh_deformer *deformer, const sulfur_scene_instance *instance,
    uint32_t node, sulfur_compute_timing *timing)
{
    sulfur_status status = deformer->pipeline != NULL ? SULFUR_STATUS_SUCCESS : prepare_gpu(deformer);
    if (status == SULFUR_STATUS_SUCCESS) status = update_gpu_inputs(deformer, instance, node);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_compute_buffer_binding bindings[8];
    for (uint32_t i = 0U; i < 8U; ++i) {
        bindings[i] = (sulfur_compute_buffer_binding){i, deformer->buffers[i], 0U, deformer->buffers[i]->size};
    }
    const uint32_t count = deformer->geometry.vertex_count;
    const uint64_t offset = deformer->mesh->geometry->vertex_offset;
    const uint64_t alignment = deformer->mesh->context->device->info->limits.min_storage_buffer_offset_alignment;
    const uint64_t leading = offset % alignment;
    const uint64_t words = (uint64_t)count * (deformer->stride / sizeof(float));
    if (leading / sizeof(float) > UINT32_MAX || words > UINT32_MAX - leading / sizeof(float)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    bindings[0].offset = offset - leading;
    bindings[0].size = leading + words * sizeof(float);
    const uint32_t constants[] = {count, deformer->stride / sizeof(float), deformer->joint_count, deformer->shape_count,
        deformer->has_tangents, deformer->geometry.tangent_offset, (uint32_t)(leading / sizeof(float))};
    const sulfur_compute_dispatch dispatch = {.bindings = bindings, .binding_count = 8U,
        .push_constants = constants, .push_constant_size = sizeof(constants), .workgroups = {(count - 1U) / 64U + 1U,1U,1U}};
    return sulfur_compute_execute(deformer->pipeline, &dispatch, timing);
}

static sulfur_status run_cpu(sulfur_graphics_mesh_deformer *deformer, const sulfur_scene_instance *instance, uint32_t node)
{
    const uint32_t count = deformer->geometry.vertex_count;
    const sulfur_mesh_asset *mesh = &deformer->source->geometry;
    if (deformer->packed == NULL) {
        if (count > SIZE_MAX / deformer->stride) return SULFUR_STATUS_INVALID_RANGE;
        float *packed = calloc(count, deformer->stride);
        sulfur_vec3f *positions = calloc(count, sizeof(*positions));
        sulfur_vec3f *normals = mesh->normals != NULL ? calloc(count, sizeof(*normals)) : NULL;
        sulfur_vec3f *tangents = deformer->has_tangents ? calloc(count, sizeof(*tangents)) : NULL;
        if (packed == NULL || positions == NULL || (mesh->normals != NULL && normals == NULL) ||
            (deformer->has_tangents && tangents == NULL)) {
            free(packed);
            free(positions);
            free(normals);
            free(tangents);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        deformer->packed = packed;
        deformer->positions = positions;
        deformer->normals = normals;
        deformer->tangents = tangents;
    }
    sulfur_status status = sulfur_scene_deform_cpu(instance, node, deformer->positions, deformer->normals, deformer->tangents, count);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    for (uint32_t i = 0U; i < count; ++i) {
        float *out = deformer->packed + (size_t)i * (deformer->stride / sizeof(float));
        const sulfur_vec3f p = deformer->positions[i];
        const sulfur_vec4f color = mesh->colors != NULL ? mesh->colors[i] : (sulfur_vec4f){1,1,1,1};
        const sulfur_vec2f uv = mesh->texcoords != NULL ? mesh->texcoords[i] : (sulfur_vec2f){0};
        memcpy(out, (float[]){p.x,p.y,p.z,color.x,color.y,color.z,color.w,uv.x,uv.y}, 9U * sizeof(float));
        if (deformer->normals != NULL) {
            const sulfur_vec3f n = deformer->normals[i];
            memcpy(out + 9U, (float[]){n.x,n.y,n.z}, 3U * sizeof(float));
        }
    }
    if (deformer->has_tangents) {
        status = sulfur_buffer_write(deformer->buffers[6],0U,deformer->tangents,deformer->buffers[6]->size);
    }
    if (status == SULFUR_STATUS_SUCCESS && deformer->geometry.tangent_offset != 0) {
        void *mapped = NULL;
        status = sulfur_buffer_map(deformer->buffers[7],
            (uint64_t)deformer->geometry.tangent_offset * sizeof(sulfur_vec4f),
            (uint64_t)count * sizeof(sulfur_vec4f), SULFUR_MAP_READ_WRITE, &mapped);
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_vec4f *attributes = mapped;
            for (uint32_t i = 0; i < count; ++i) {
                const sulfur_vec3f tangent = deformer->tangents[i];
                attributes[i].x = tangent.x;
                attributes[i].y = tangent.y;
                attributes[i].z = tangent.z;
            }
            status = sulfur_buffer_unmap(deformer->buffers[7]);
        }
    }
    return status == SULFUR_STATUS_SUCCESS ?
        sulfur_buffer_write(deformer->geometry.vertices,0U,deformer->packed,deformer->geometry.vertices->size) : status;
}

struct deformation_work {
    sulfur_graphics_mesh_deformer *deformer;
    const sulfur_scene_instance *instance;
    uint32_t node;
    sulfur_compute_timing *timing;
};

static sulfur_status deform_native(void *user)
{
    const struct deformation_work *work = user;
    return run_cpu(work->deformer, work->instance, work->node);
}

static sulfur_status deform_vulkan(void *user)
{
    const struct deformation_work *work = user;
    return run_gpu(work->deformer, work->instance, work->node, work->timing);
}

sulfur_status sulfur_graphics_mesh_deformer_update(sulfur_graphics_mesh_deformer *deformer,
    const sulfur_scene_instance *instance, uint32_t node, sulfur_deformation_policy policy, sulfur_compute_timing *timing)
{
    if (deformer == NULL || sulfur_scene_node_mesh(instance, node) != deformer->source || policy > SULFUR_DEFORMATION_VULKAN ||
        policy < SULFUR_DEFORMATION_AUTO) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (deformer->geometry.frame_references != 0U) return SULFUR_STATUS_RESOURCE_BUSY;
    if (timing != NULL) *timing = (sulfur_compute_timing){0};
    sulfur_status status = sulfur_graphics_flush_shader_work(deformer->mesh->context);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (policy == SULFUR_DEFORMATION_AUTO && deformer->mesh->geometry->shared_buffers) {
        status = run_gpu(deformer, instance, node, timing);
    } else if (policy == SULFUR_DEFORMATION_AUTO) {
        const uint32_t count = deformer->geometry.vertex_count;
        const uint32_t influences = deformer->source->skin != NULL ? deformer->source->skin->influence_count : 0;
        const double work = count * (12.0 + 8.0 * deformer->source->morph_count) + 48.0 * influences;
        struct deformation_work task = {deformer, instance, node, timing};
        status = sulfur_scheduler_execute_external_resident(&deformer->execution,
            deformer->mesh->context->device->info->type, count, work, deformer->gpu_threshold,
            deform_native, deform_vulkan, &task);
    } else if (policy == SULFUR_DEFORMATION_VULKAN) {
        status = run_gpu(deformer, instance, node, timing);
    } else {
        status = run_cpu(deformer, instance, node);
    }
    deformer->ready = status == SULFUR_STATUS_SUCCESS;
    if (deformer->ready) deformer->geometry.revision = ++deformer->mesh->context->resource_revision;
    return status;
}

sulfur_graphics_geometry *sulfur_deformer_draw_geometry(const sulfur_graphics_mesh_deformer *deformer,
    const sulfur_graphics_mesh *mesh)
{
    return deformer != NULL && deformer->mesh->geometry == mesh->geometry && deformer->ready ?
        (sulfur_graphics_geometry *)&deformer->geometry : NULL;
}

sulfur_status sulfur_graphics_mesh_deformer_get_vertices(const sulfur_graphics_mesh_deformer *deformer,
    sulfur_buffer **buffer, uint32_t *stride)
{
    if (deformer == NULL || buffer == NULL || stride == NULL || !deformer->ready) return SULFUR_STATUS_INVALID_ARGUMENT;
    *buffer = deformer->geometry.vertices;
    *stride = deformer->stride;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_mesh_deformer_get_tangents(const sulfur_graphics_mesh_deformer *deformer,
    sulfur_buffer **buffer)
{
    if (deformer == NULL || buffer == NULL || !deformer->ready) return SULFUR_STATUS_INVALID_ARGUMENT;
    *buffer = deformer->has_tangents ? deformer->buffers[6] : NULL;
    return deformer->has_tangents ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_UNSUPPORTED;
}

bool sulfur_graphics_mesh_deformer_busy(const sulfur_graphics_mesh_deformer *deformer)
{
    return deformer != NULL && deformer->geometry.frame_references != 0U;
}

sulfur_status sulfur_graphics_mesh_deformer_destroy(sulfur_graphics_mesh_deformer *deformer)
{
    if (deformer == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (deformer->geometry.frame_references != 0U) return SULFUR_STATUS_RESOURCE_BUSY;
    const VkResult result = sulfur_device_queue_wait_idle(deformer->mesh->context->device);
    if (result != VK_SUCCESS && result != VK_ERROR_DEVICE_LOST) {
        return sulfur_vk_status(result);
    }
    drop_gpu(deformer);
    sulfur_buffer_destroy(deformer->buffers[7]);
    sulfur_buffer_destroy(deformer->buffers[6]);
    sulfur_buffer_destroy(deformer->geometry.vertices);
    free(deformer->packed);
    free(deformer->positions);
    free(deformer->normals);
    free(deformer->tangents);
    --deformer->mesh->context->geometry_count;
    --deformer->mesh->deformers;
    free(deformer);
    return sulfur_vk_status(result);
}
