#include <sulfur/graphics_scene.h>
#include <sulfur/math/arithmetic.h>

#include "graphics/mesh_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

struct occurrence_resource {
    sulfur_graphics_mesh *variant;
    sulfur_graphics_mesh_deformer *deformer;
    const sulfur_scene_mesh *source;
    void *pose, *sample;
    size_t pose_bytes;
    uint64_t pose_revision, morph_position_revision, material_revision, mesh_revision, vertex_revision;
    uint32_t mesh, occurrence;
    sulfur_deformation_policy policy;
    bool pose_valid;
    sulfur_mat4f model;
};

struct occurrence_shader {
    uint32_t occurrence, section, mesh;
    sulfur_graphics_shader_material material;
};

struct scene_draw_item {
    const sulfur_graphics_shader_material *shader;
    uint32_t occurrence, section, mesh;
    sulfur_coverage coverage;
    float depth;
    bool back, transmission, variant;
    size_t particle;
};

struct scene_particle_pose {
    sulfur_mat4f model;
    sulfur_graphics_instance_style style;
    const sulfur_graphics_mesh *mesh;
    bool unlit;
    sulfur_graphics_soft_fade soft;
};

struct scene_light {
    sulfur_graphics_light light;
    uint32_t occurrence;
    bool scoped;
};

struct scene_backdrop {
    struct scene_backdrop *next;
    const sulfur_environment_source *source;
    sulfur_graphics_environment *resource;
    uint64_t revision;
};

struct scene_decal_resource {
    const sulfur_scene_decal *decal;
    sulfur_graphics_mesh *mesh;
    uint64_t sequence, geometry_revision, material_revision;
    sulfur_vec3d origin;
    int32_t order;
    uint32_t occurrence;
    bool used, empty;
};

struct sulfur_graphics_scene_renderer {
    sulfur_graphics_context *context;
    const sulfur_scene_instance *instance;
    const sulfur_scene_asset *asset;
    sulfur_graphics_mesh **meshes;
    uint32_t *mesh_order;
    uint64_t *mesh_revisions;
    struct occurrence_resource *occurrences;
    struct occurrence_shader *shaders;
    size_t shader_count, shader_capacity;
    uint32_t *occurrence_index, *visible;
    uint32_t occurrence_count, occurrence_slots, mesh_slots;
    bool *mesh_references;
    bool retiring_meshes, retiring_occurrences;
    uint64_t structure_revision;
    size_t occurrence_capacity, visible_capacity;
    struct scene_light *lights;
    size_t light_capacity;
    struct scene_draw_item *items;
    size_t item_capacity;
    sulfur_mat4f *instance_models;
    size_t instance_capacity;
    struct scene_particle_pose *particles;
    size_t particle_capacity, particle_count;
    sulfur_graphics_instance_style *instance_styles;
    size_t instance_style_capacity;
    sulfur_graphics_mesh *particle_billboard;
    uint64_t particle_resource_revision;
    struct scene_decal_resource *decals;
    size_t decal_count, decal_capacity;
    uint64_t decal_revision;
    bool decals_pending;
    sulfur_graphics_shadow_caster *casters;
    size_t caster_capacity;
    sulfur_graphics_target *atlas;
    sulfur_graphics_shadow_view *shadow_views;
    size_t shadow_capacity;
    sulfur_graphics_environment *environment;
    struct scene_backdrop *backdrops;
    const sulfur_environment_source *environment_source;
    sulfur_environment_quality environment_quality;
    uint64_t revision, material_revision, lighting_revision, shadow_hash;
    sulfur_vec3d light_origin, item_origin;
    sulfur_mat4f item_view, item_projection;
    bool item_unlit;
    uint64_t item_revision;
    uint32_t item_filter;
    sulfur_deformation_policy policy;
    sulfur_graphics_scene_stats stats;
    size_t mesh_draw_calls;
    bool prepared, lights_prepared, shadow_ready, has_scoped_lights, items_prepared;
    bool upload_incomplete;
    uint32_t upload_budget;
    bool shared_mesh_buffers;
};

static sulfur_status reserve(void *data, size_t count, size_t width, size_t *capacity, void **out)
{
    if (count <= *capacity) {
        *out = data;
        return SULFUR_STATUS_SUCCESS;
    }
    if (count > SIZE_MAX / width) return SULFUR_STATUS_INVALID_RANGE;
    size_t next = *capacity > 8U ? *capacity : 8U;
    while (next < count) {
        next = next > SIZE_MAX / width / 2U ? count : next * 2U;
    }
    void *array = realloc(data,next*width);
    if (array == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    *out = array;
    *capacity = next;
    return SULFUR_STATUS_SUCCESS;
}

static bool same_origin(sulfur_vec3d a, sulfur_vec3d b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

static void release_storage(sulfur_graphics_scene_renderer *renderer)
{
    for (size_t i = 0; i < renderer->shader_count; ++i) {
        graphics_shader_release_material(&renderer->shaders[i].material);
    }
    free(renderer->shaders);
    free(renderer->shadow_views);
    free(renderer->casters);
    free(renderer->items);
    free(renderer->instance_models);
    free(renderer->instance_styles);
    free(renderer->particles);
    free(renderer->decals);
    free(renderer->lights);
    free(renderer->occurrence_index);
    free(renderer->visible);
    free(renderer->occurrences);
    free(renderer->mesh_order);
    free(renderer->mesh_revisions);
    free(renderer->mesh_references);
    free(renderer->meshes);
    free(renderer);
}

sulfur_status sulfur_graphics_scene_renderer_create(sulfur_graphics_context *context,
    const sulfur_scene_instance *instance, sulfur_graphics_scene_renderer **out)
{
    if (out == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *out = NULL;
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(instance);
    if (context == NULL || asset == NULL || context->scene_renderer_count == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_graphics_scene_renderer *renderer = calloc(1U,sizeof(*renderer));
    if (renderer == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    renderer->context = context;
    renderer->instance = instance;
    renderer->asset = asset;
    renderer->occurrence_slots = asset->node_count;
    renderer->mesh_slots = asset->mesh_count;
    if (asset->mesh_count != 0U) {
        renderer->meshes = calloc(asset->mesh_count,sizeof(*renderer->meshes));
        renderer->mesh_order = calloc(asset->mesh_count,sizeof(*renderer->mesh_order));
        renderer->mesh_revisions = calloc(asset->mesh_count,sizeof(*renderer->mesh_revisions));
    }
    if (asset->node_count != 0U) {
        renderer->occurrence_index = calloc(asset->node_count,sizeof(*renderer->occurrence_index));
    }
    if ((asset->mesh_count != 0U && (renderer->meshes == NULL || renderer->mesh_order == NULL || renderer->mesh_revisions == NULL)) ||
        (asset->node_count != 0U && renderer->occurrence_index == NULL)) {
        release_storage(renderer);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    ++context->scene_renderer_count;
    *out = renderer;
    return SULFUR_STATUS_SUCCESS;
}

static size_t shader_lower_bound(const sulfur_graphics_scene_renderer *renderer, uint32_t occurrence, uint32_t section)
{
    size_t first = 0, last = renderer->shader_count;
    while (first < last) {
        const size_t middle = first + (last - first) / 2;
        const struct occurrence_shader *entry = &renderer->shaders[middle];
        if (entry->occurrence < occurrence || (entry->occurrence == occurrence && entry->section < section)) {
            first = middle + 1;
        } else {
            last = middle;
        }
    }
    return first;
}

static sulfur_status upload_mesh(sulfur_graphics_scene_renderer *renderer, uint32_t id,
    const sulfur_graphics_geometry_buffers *buffers);

sulfur_status sulfur_graphics_scene_renderer_set_mesh_buffers(sulfur_graphics_scene_renderer *renderer,
    uint32_t mesh, const sulfur_graphics_geometry_buffers *buffers)
{
    if (renderer == NULL || buffers == NULL || mesh >= renderer->mesh_slots ||
        sulfur_scene_instance_mesh_resource(renderer->instance, mesh, NULL) == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = renderer->meshes[mesh] == NULL ? upload_mesh(renderer, mesh, buffers)
        : sulfur_graphics_mesh_set_geometry_buffers(renderer->meshes[mesh], buffers);
    if (status == SULFUR_STATUS_SUCCESS) {
        renderer->shared_mesh_buffers = true;
    }
    return status;
}

sulfur_status sulfur_graphics_scene_renderer_set_occurrence_shader(sulfur_graphics_scene_renderer *renderer,
    uint32_t occurrence, uint32_t section, const sulfur_graphics_shader_material *material)
{
    if (renderer == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    const size_t index = shader_lower_bound(renderer, occurrence, section);
    const bool exists = index < renderer->shader_count && renderer->shaders[index].occurrence == occurrence &&
        renderer->shaders[index].section == section;
    if (material == NULL && exists) {
        struct occurrence_shader *entry = &renderer->shaders[index];
        graphics_shader_release_material(&entry->material);
        --renderer->shader_count;
        memmove(entry, entry + 1, (renderer->shader_count - index) * sizeof(*entry));
        renderer->items_prepared = false;
        return SULFUR_STATUS_SUCCESS;
    }

    uint32_t mesh;
    sulfur_status status = sulfur_scene_instance_get_associations(renderer->instance, occurrence, &mesh, NULL, NULL);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const sulfur_scene_mesh *source = sulfur_scene_instance_mesh_resource(renderer->instance, mesh, NULL);
    if (source == NULL || section >= source->geometry.section_count) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (material == NULL) return SULFUR_STATUS_SUCCESS;

    status = graphics_shader_retain_material(renderer->context, material);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (exists) {
        graphics_shader_release_material(&renderer->shaders[index].material);
    } else {
        void *storage;
        status = reserve(renderer->shaders, renderer->shader_count + 1, sizeof(*renderer->shaders),
            &renderer->shader_capacity, &storage);
        if (status != SULFUR_STATUS_SUCCESS) {
            graphics_shader_release_material(material);
            return status;
        }
        renderer->shaders = storage;
        struct occurrence_shader *entry = &renderer->shaders[index];
        memmove(entry + 1, entry, (renderer->shader_count - index) * sizeof(*entry));
        ++renderer->shader_count;
    }
    renderer->shaders[index] = (struct occurrence_shader){occurrence, section, mesh, *material};
    renderer->items_prepared = false;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_scene_camera_prepare(const sulfur_scene_instance *instance, uint32_t occurrence,
    float aspect, sulfur_graphics_scene_camera *out)
{
    if (out == NULL || !isfinite(aspect) || aspect <= 0.f || !sulfur_scene_instance_is_evaluated(instance)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_scene_camera_pose pose;
    sulfur_status status = sulfur_scene_instance_camera_pose(instance,occurrence,aspect,&pose);
    sulfur_mat3d view;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_quatd_to_mat3(sulfur_quatd_conjugate(pose.orientation),&view);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_graphics_scene_camera result = {.origin = pose.origin,
        .view = {{(float)view.m[0],(float)view.m[1],(float)view.m[2],0,
            (float)view.m[3],(float)view.m[4],(float)view.m[5],0,
            (float)view.m[6],(float)view.m[7],(float)view.m[8],0,0,0,0,1}},
        .near_plane = pose.near_plane, .far_plane = pose.far_plane,
        .reverse_winding = pose.orthographic && (pose.orthographic_flip_x != pose.orthographic_flip_y)};
    status = sulfur_scene_camera_projection(&pose,aspect,&result.projection);
    if (status == SULFUR_STATUS_SUCCESS) *out = result;
    return status;
}

sulfur_status sulfur_graphics_scene_camera_ray(const sulfur_graphics_scene_camera *camera, sulfur_vec2f ndc,
    sulfur_rayd *ray)
{
    if (camera == NULL || ray == NULL || !isfinite(ndc.x) || !isfinite(ndc.y)) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_mat4d inverse;
    const sulfur_mat4d clip = sulfur_mat4d_multiply(sulfur_transform_widen_f32(camera->projection),
        sulfur_transform_widen_f32(camera->view));
    sulfur_status status = sulfur_mat4d_inverse(clip,&inverse);
    sulfur_vec3d near, far;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_transform_point_f64(inverse,(sulfur_vec3d){ndc.x,ndc.y,0},&near);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_transform_point_f64(inverse,(sulfur_vec3d){ndc.x,ndc.y,.5},&far);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    *ray = (sulfur_rayd){sulfur_vec3d_add(camera->origin,near),sulfur_vec3d_sub(far,near)};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status upload_mesh(sulfur_graphics_scene_renderer *renderer, uint32_t id,
    const sulfur_graphics_geometry_buffers *buffers)
{
    uint64_t revision;
    const sulfur_mesh_asset *asset = &sulfur_scene_instance_mesh_resource(renderer->instance,id,&revision)->geometry;
    sulfur_graphics_mesh *owner = NULL;
    for (uint32_t i = 0U; i < renderer->stats.meshes && asset->image_count != 0U; ++i) {
        sulfur_graphics_mesh *candidate = renderer->meshes[renderer->mesh_order[i]];
        if (candidate->image_owner == NULL && sulfur_graphics_mesh_images_match(candidate,asset)) {
            owner = candidate;
            break;
        }
    }
    sulfur_graphics_mesh **mesh = &renderer->meshes[id];
    const sulfur_scene_asset *source = sulfur_scene_instance_get_source_asset(renderer->instance);
    const sulfur_scene *shared = source != NULL && id < source->mesh_count &&
        source->meshes[id].geometry.positions == asset->positions &&
        source->meshes[id].geometry.indices == asset->indices &&
        sulfur_scene_instance_mesh_geometry_revision(renderer->instance, id) == 0 ? source->native_scene : NULL;
    const sulfur_status status = buffers != NULL ? sulfur_graphics_mesh_create_from_buffers(renderer->context, asset, buffers, mesh)
        : sulfur_graphics_mesh_create_scene_resource(renderer->context, asset, shared, id, owner,
            renderer->meshes, renderer->asset->mesh_count, mesh);
    if (status == SULFUR_STATUS_SUCCESS) {
        renderer->mesh_order[renderer->stats.meshes++] = id;
        renderer->mesh_revisions[id] = revision;
        (*mesh)->source_geometry_revision = sulfur_scene_instance_mesh_geometry_revision(renderer->instance,id);
        ++renderer->stats.mesh_uploads;
    }
    return status;
}

static sulfur_status destroy_occurrence(sulfur_graphics_scene_renderer *renderer, struct occurrence_resource *item)
{
    sulfur_status result = SULFUR_STATUS_SUCCESS;
    if (item->deformer != NULL) {
        const sulfur_status status = sulfur_graphics_mesh_deformer_destroy(item->deformer);
        if (status != SULFUR_STATUS_SUCCESS && status != SULFUR_STATUS_DEVICE_LOST) return status;
        result = status;
        --renderer->stats.deformers;
        item->deformer = NULL;
    }
    if (item->variant != NULL) {
        const sulfur_status status = sulfur_graphics_mesh_destroy(item->variant);
        if (status != SULFUR_STATUS_SUCCESS && status != SULFUR_STATUS_DEVICE_LOST) return status;
        if (status != SULFUR_STATUS_SUCCESS) result = status;
        --renderer->stats.material_variants;
        item->variant = NULL;
    }
    free(item->pose);
    free(item->sample);
    *item = (struct occurrence_resource){.mesh = UINT32_MAX,.occurrence = item->occurrence};
    return result;
}

static sulfur_status sample_deformation(sulfur_graphics_scene_renderer *renderer, uint32_t occurrence,
    struct occurrence_resource *item, sulfur_graphics_mesh *mesh, sulfur_deformation_policy policy, uint64_t revision)
{
    const sulfur_scene_mesh *source = item->source;
    const uint32_t joints = source->skin != NULL ? source->skin->joint_count : 0U;
    if (source->morph_count == 0U && joints == 0U) return SULFUR_STATUS_SUCCESS;
    const sulfur_graphics_geometry *geometry = mesh->geometry;
    const uint64_t vertex_revision = geometry->shared_buffers ? geometry->vertices->content_revision : 0U;
    if (item->pose_valid && item->pose_revision == revision && item->policy == policy &&
        item->vertex_revision == vertex_revision) return SULFUR_STATUS_SUCCESS;
    const uint64_t morph_revision = sulfur_scene_instance_morph_position_revision(renderer->instance,occurrence);
    if (item->pose == NULL) {
        const uint64_t bytes = (uint64_t)joints*(sizeof(sulfur_mat4f)+sizeof(sulfur_mat3f)) +
            (uint64_t)source->morph_count*sizeof(float);
        if (bytes > SIZE_MAX) return SULFUR_STATUS_INVALID_RANGE;
        void *pose = malloc((size_t)bytes), *sample = malloc((size_t)bytes);
        if (pose == NULL || sample == NULL) {
            free(pose);
            free(sample);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        item->pose = pose;
        item->sample = sample;
        item->pose_bytes = (size_t)bytes;
    }
    sulfur_mat4f *matrices = item->sample;
    sulfur_mat3f *normals = (void *)(matrices+joints);
    float *morphs = (void *)(normals+joints);
    sulfur_status status = joints != 0U ? sulfur_scene_skin_palette(renderer->instance,occurrence,matrices,normals,joints) :
        SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0U; i < source->morph_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_scene_instance_get_morph(renderer->instance,occurrence,i,&morphs[i]);
    }
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (!item->pose_valid || item->policy != policy || item->morph_position_revision != morph_revision ||
        item->vertex_revision != vertex_revision ||
        memcmp(item->pose,item->sample,item->pose_bytes) != 0) {
        if (item->deformer == NULL) {
            status = sulfur_graphics_mesh_deformer_create(mesh,source,0U,&item->deformer);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            ++renderer->stats.deformers;
        }
        status = sulfur_graphics_mesh_deformer_update(item->deformer,renderer->instance,occurrence,policy,NULL);
        if (status != SULFUR_STATUS_SUCCESS) {
            if (status != SULFUR_STATUS_RESOURCE_BUSY) item->pose_valid = false;
            return status;
        }
        void *old = item->pose;
        item->pose = item->sample;
        item->sample = old;
        item->pose_valid = true;
        ++renderer->stats.deformation_updates;
    }
    item->policy = policy;
    item->morph_position_revision = morph_revision;
    item->pose_revision = revision;
    item->vertex_revision = vertex_revision;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status resize_scene_storage(sulfur_graphics_scene_renderer *renderer,const sulfur_scene_asset *asset)
{
    if (asset->node_count > renderer->occurrence_slots) {
        const uint32_t count = asset->node_count;
        uint32_t *indices = calloc(count,sizeof(*indices));
        if (indices == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        if (renderer->occurrence_slots != 0) {
            memcpy(indices,renderer->occurrence_index,(size_t)renderer->occurrence_slots*sizeof(*indices));
        }
        free(renderer->occurrence_index);
        renderer->occurrence_index = indices;
        renderer->occurrence_slots = count;
    }
    if (asset->mesh_count > renderer->mesh_slots) {
        const uint32_t count = asset->mesh_count, old = renderer->mesh_slots;
        sulfur_graphics_mesh **meshes = calloc(count,sizeof(*meshes));
        uint32_t *order = calloc(count,sizeof(*order));
        uint64_t *revisions = calloc(count,sizeof(*revisions));
        if (meshes == NULL || order == NULL || revisions == NULL) {
            free(meshes);
            free(order);
            free(revisions);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        if (old != 0) {
            memcpy(meshes,renderer->meshes,(size_t)old*sizeof(*meshes));
            memcpy(order,renderer->mesh_order,(size_t)old*sizeof(*order));
            memcpy(revisions,renderer->mesh_revisions,(size_t)old*sizeof(*revisions));
        }
        free(renderer->meshes);
        free(renderer->mesh_order);
        free(renderer->mesh_revisions);
        free(renderer->mesh_references);
        renderer->meshes = meshes;
        renderer->mesh_order = order;
        renderer->mesh_revisions = revisions;
        renderer->mesh_references = NULL;
        renderer->mesh_slots = count;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status retire_scene_meshes(sulfur_graphics_scene_renderer *renderer)
{
    renderer->retiring_meshes = false;
    for (uint32_t slot = renderer->stats.meshes; slot != 0;) {
        --slot;
        const uint32_t id = renderer->mesh_order[slot];
        sulfur_graphics_mesh *mesh = renderer->meshes[id];
        if (renderer->mesh_references[id] || mesh->variants != 0 || mesh->geometry->shared_buffers) continue;
        const sulfur_status status = sulfur_graphics_mesh_destroy(mesh);
        if (status == SULFUR_STATUS_RESOURCE_BUSY) {
            renderer->retiring_meshes = true;
            continue;
        }
        if (status != SULFUR_STATUS_SUCCESS && status != SULFUR_STATUS_DEVICE_LOST) return status;
        renderer->meshes[id] = NULL;
        renderer->mesh_revisions[id] = 0;
        memmove(renderer->mesh_order+slot,renderer->mesh_order+slot+1,
            (renderer->stats.meshes-slot-1)*sizeof(*renderer->mesh_order));
        --renderer->stats.meshes;
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status prepare_mesh(sulfur_graphics_scene_renderer *renderer, uint32_t id, const sulfur_scene_mesh *source)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (renderer->meshes[id] == NULL) {
        status = upload_mesh(renderer,id,NULL);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    sulfur_graphics_mesh *mesh = renderer->meshes[id];
    uint64_t mesh_revision;
    (void)sulfur_scene_instance_mesh_resource(renderer->instance,id,&mesh_revision);
    if (renderer->mesh_revisions[id] != mesh_revision) {
        const uint64_t geometry_revision = sulfur_scene_instance_mesh_geometry_revision(renderer->instance,id);
        if (source->geometry.section_count != mesh->section_count) {
            for (uint32_t j = 0; j < renderer->occurrence_count; ++j) {
                struct occurrence_resource *dependent = &renderer->occurrences[j];
                if (dependent->mesh != id) continue;
                status = destroy_occurrence(renderer, dependent);
                if (status != SULFUR_STATUS_SUCCESS) return status;
            }
        }
        status = sulfur_graphics_mesh_update_attributes(mesh,&source->geometry,
            mesh->source_geometry_revision != geometry_revision);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        mesh->source_geometry_revision = geometry_revision;
        renderer->mesh_revisions[id] = mesh_revision;
        ++renderer->stats.mesh_attribute_updates;
    }
    return status;
}

static int decal_order(const void *left, const void *right)
{
    const struct scene_decal_resource *a = left, *b = right;
    if (a->order != b->order) return (a->order > b->order) - (a->order < b->order);
    return (a->sequence > b->sequence) - (a->sequence < b->sequence);
}

/* Keeps one Graphics mesh for each active decal, created with its material and images and updated in
   place when the projected geometry changes. Meshes whose decals are gone are released. */
static sulfur_status prepare_decals(sulfur_graphics_scene_renderer *renderer)
{
    renderer->decals_pending = false;
    for (size_t i = 0; i < renderer->decal_count; ++i) {
        renderer->decals[i].used = false;
    }
    for (const sulfur_scene_decal *decal = sulfur_scene_instance_next_decal(renderer->instance, NULL); decal != NULL;
         decal = sulfur_scene_instance_next_decal(renderer->instance, decal)) {
        if (!sulfur_scene_decal_is_active(decal)) {
            continue;
        }
        const uint64_t sequence = sulfur_scene_decal_sequence(decal);
        struct scene_decal_resource *resource = NULL;
        for (size_t i = 0; i < renderer->decal_count && resource == NULL; ++i) {
            if (renderer->decals[i].decal == decal && renderer->decals[i].sequence == sequence) {
                resource = &renderer->decals[i];
            }
        }
        if (resource == NULL) {
            void *storage;
            sulfur_status status = reserve(renderer->decals, renderer->decal_count + 1, sizeof(*renderer->decals),
                &renderer->decal_capacity, &storage);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            renderer->decals = storage;
            resource = &renderer->decals[renderer->decal_count++];
            *resource = (struct scene_decal_resource){.decal = decal, .sequence = sequence};
        }
        resource->used = true;
        resource->order = sulfur_scene_decal_order(decal);
        resource->occurrence = sulfur_scene_decal_occurrence(decal);
        const sulfur_mesh_asset *geometry;
        sulfur_vec3d origin;
        uint64_t revision;
        sulfur_status status = sulfur_scene_decal_geometry(decal, &geometry, &origin, &revision);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        resource->empty = geometry->index_count == 0;
        if (resource->empty || resource->geometry_revision == revision) {
            continue;
        }
        const uint64_t material = sulfur_scene_decal_material_revision(decal);
        if (resource->mesh == NULL || resource->material_revision != material) {
            sulfur_graphics_mesh *mesh = NULL;
            status = sulfur_graphics_mesh_create(renderer->context, geometry, &mesh);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            if (resource->mesh != NULL) {
                status = sulfur_graphics_mesh_destroy(resource->mesh);
                if (status != SULFUR_STATUS_SUCCESS) {
                    (void)sulfur_graphics_mesh_destroy(mesh);
                    return status;
                }
            }
            resource->mesh = mesh;
            resource->material_revision = material;
        } else {
            status = sulfur_graphics_mesh_update_attributes(resource->mesh, geometry, true);
            if (status == SULFUR_STATUS_RESOURCE_BUSY) {
                renderer->decals_pending = true;
                continue;
            }
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        resource->geometry_revision = revision;
        resource->origin = origin;
    }
    size_t kept = 0;
    for (size_t i = 0; i < renderer->decal_count; ++i) {
        struct scene_decal_resource *resource = &renderer->decals[i];
        if (!resource->used && resource->mesh != NULL && sulfur_graphics_mesh_destroy(resource->mesh) == SULFUR_STATUS_SUCCESS) {
            resource->mesh = NULL;
        }
        if (resource->used || resource->mesh != NULL) {
            renderer->decals[kept++] = *resource;
        }
    }
    renderer->decal_count = kept;
    qsort(renderer->decals, renderer->decal_count, sizeof(*renderer->decals), decal_order);
    renderer->decal_revision = sulfur_scene_instance_decal_revision(renderer->instance);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status prepare_particle_meshes(sulfur_graphics_scene_renderer *renderer, bool check_meshes)
{
    const sulfur_scene_instance *instance = renderer->instance;
    for (const sulfur_scene_particle_emitter *emitter = sulfur_scene_instance_next_particle_emitter(instance, NULL);
        emitter != NULL; emitter = sulfur_scene_instance_next_particle_emitter(instance, emitter)) {
        const uint32_t id = sulfur_scene_particle_emitter_presentation(emitter).mesh;
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        if (id != UINT32_MAX) {
            const sulfur_scene_mesh *source = sulfur_scene_instance_mesh_resource(instance, id, NULL);
            if (source == NULL || source->geometry.vertex_count == 0 || source->geometry.index_count == 0 ||
                source->geometry.section_count == 0) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            if (check_meshes) {
                renderer->mesh_references[id] = true;
            }
            status = prepare_mesh(renderer, id, source);
        } else if (renderer->particle_billboard == NULL) {
            sulfur_primitive_mesh *plane = NULL;
            const sulfur_primitive_plane_description description = {1, 1, 1, 1, {0,0,1}, {0,1,0}, false};
            status = sulfur_primitive_plane(&description, NULL, &plane);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_mesh_create_from_primitive(renderer->context, plane, &renderer->particle_billboard);
            }
            sulfur_primitive_mesh_destroy(plane);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_scene_renderer_prepare(sulfur_graphics_scene_renderer *renderer,
    sulfur_deformation_policy policy)
{
    if (renderer == NULL || !sulfur_scene_instance_is_evaluated(renderer->instance) ||
        policy < SULFUR_DEFORMATION_AUTO || policy > SULFUR_DEFORMATION_VULKAN) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_scene_instance *instance = renderer->instance;
    const uint64_t revision = sulfur_scene_instance_revision(instance);
    const uint64_t materials = sulfur_scene_instance_material_revision(instance);
    const uint64_t structure = sulfur_scene_instance_structure_revision(instance);
    const uint64_t particle_resources = sulfur_scene_instance_particle_resource_revision(instance);
    if (renderer->prepared && !renderer->upload_incomplete && renderer->revision == revision &&
        renderer->material_revision == materials &&
        renderer->policy == policy && renderer->particle_resource_revision == particle_resources && !renderer->retiring_occurrences &&
        renderer->decal_revision == sulfur_scene_instance_decal_revision(instance) && !renderer->decals_pending) {
        for (uint32_t i = 0; renderer->shared_mesh_buffers && i < renderer->occurrence_count; ++i) {
            struct occurrence_resource *item = &renderer->occurrences[i];
            if (item->deformer != NULL && renderer->meshes[item->mesh]->geometry->shared_buffers) {
                sulfur_graphics_mesh *mesh = renderer->meshes[item->mesh];
                sulfur_status status = sample_deformation(renderer, item->occurrence, item, mesh, policy, revision);
                if (status != SULFUR_STATUS_SUCCESS) {
                    return status;
                }
            }
        }
        return renderer->retiring_meshes ? retire_scene_meshes(renderer) : SULFUR_STATUS_SUCCESS;
    }
    const bool continuing_upload = renderer->upload_incomplete;
    renderer->prepared = false;
    if (!continuing_upload) graphics_mesh_clear_image_requirements(renderer->context);
    if (continuing_upload || renderer->material_revision != materials) {
        renderer->items_prepared = false;
        renderer->item_revision = 0U;
        renderer->shadow_ready = false;
    }
    renderer->asset = sulfur_scene_instance_get_asset(instance);
    sulfur_status storage_status = resize_scene_storage(renderer,renderer->asset);
    if (storage_status != SULFUR_STATUS_SUCCESS) return storage_status;
    const bool check_meshes = renderer->structure_revision != structure || renderer->retiring_meshes ||
        renderer->retiring_occurrences || renderer->particle_resource_revision != particle_resources;
    if (check_meshes && renderer->mesh_slots != 0) {
        if (renderer->mesh_references == NULL) {
            renderer->mesh_references = calloc(renderer->mesh_slots,sizeof(*renderer->mesh_references));
            if (renderer->mesh_references == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        } else {
            memset(renderer->mesh_references,0,(size_t)renderer->mesh_slots*sizeof(*renderer->mesh_references));
        }
    }
    renderer->stats.visible_occurrences = 0U;
    renderer->retiring_occurrences = false;
    uint32_t new_uploads = 0U;
    bool upload_limited = false;
    for (uint32_t i = 0U; i < renderer->asset->node_count; ++i) {
        const sulfur_scene_mesh *source = sulfur_scene_node_mesh(instance,i);
        if (source == NULL || source->geometry.vertex_count == 0U || source->geometry.index_count == 0U ||
            source->geometry.section_count == 0U) {
            source = NULL;
        }
        uint32_t slot = renderer->occurrence_index[i];
        struct occurrence_resource *item = slot != 0U ? &renderer->occurrences[slot-1U] : NULL;
        uint32_t mesh_id = UINT32_MAX;
        if (source != NULL) {
            const sulfur_status status = sulfur_scene_instance_get_associations(instance,i,&mesh_id,NULL,NULL);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        if (check_meshes && mesh_id != UINT32_MAX) renderer->mesh_references[mesh_id] = true;
        const bool changed = item == NULL || item->mesh != mesh_id;
        if (item != NULL && changed) {
            const sulfur_status status = destroy_occurrence(renderer,item);
            if (status == SULFUR_STATUS_RESOURCE_BUSY && source == NULL) {
                renderer->retiring_occurrences = true;
                continue;
            }
            if (status != SULFUR_STATUS_SUCCESS) return status;
            if (source == NULL) {
                const uint32_t last = --renderer->occurrence_count;
                renderer->occurrence_index[i] = 0;
                if (slot-1 != last) {
                    *item = renderer->occurrences[last];
                    renderer->occurrence_index[item->occurrence] = slot;
                }
                continue;
            }
        }
        bool visible;
        if (source == NULL || sulfur_scene_instance_get_visible(instance,i,&visible) != SULFUR_STATUS_SUCCESS ||
            !visible) continue;
        if (item == NULL) {
            void *storage;
            const sulfur_status status = reserve(renderer->occurrences,(size_t)renderer->occurrence_count+1U,
                sizeof(*renderer->occurrences),&renderer->occurrence_capacity,&storage);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            renderer->occurrences = storage;
            slot = ++renderer->occurrence_count;
            renderer->occurrence_index[i] = slot;
            item = &renderer->occurrences[slot-1U];
            *item = (struct occurrence_resource){.mesh = UINT32_MAX,.occurrence = i};
        }
        item->occurrence = i;
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        const bool uploading = mesh_id < renderer->mesh_slots && renderer->meshes[mesh_id] == NULL;
        status = prepare_mesh(renderer, mesh_id, source);
        if (uploading && status == SULFUR_STATUS_SUCCESS && renderer->meshes[mesh_id] != NULL) ++new_uploads;
        if (status != SULFUR_STATUS_SUCCESS) return status;
        sulfur_graphics_mesh *mesh = renderer->meshes[mesh_id];
        const uint64_t mesh_revision = renderer->mesh_revisions[mesh_id];
        if (item->variant != NULL && item->mesh_revision != mesh_revision) {
            item->variant->geometry = mesh->geometry;
            item->variant->source_positions = source->geometry.positions;
            item->variant->source_indices = source->geometry.indices;
            for (uint32_t section = 0; section < mesh->section_count; ++section) {
                const graphics_mesh_section *updated = &mesh->sections[section];
                graphics_mesh_section *front = &item->variant->sections[section];
                front->center = updated->center;
                front->first_index = updated->first_index;
                front->index_count = updated->index_count;
                if (item->variant->backs != NULL) {
                    graphics_mesh_section *back = &item->variant->backs[section];
                    back->center = updated->center;
                    back->first_index = updated->first_index;
                    back->index_count = updated->index_count;
                }
            }
        }
        const bool needs_variant = changed || item->mesh != mesh_id || item->material_revision != materials;
        item->mesh = mesh_id;
        item->mesh_revision = mesh_revision;
        if (needs_variant) {
            if (item->variant == NULL) {
                status = sulfur_graphics_mesh_create_occurrence_variant(mesh,instance,i,&item->variant);
                if (status == SULFUR_STATUS_SUCCESS && item->variant != NULL) {
                    ++renderer->stats.material_variants;
                    ++renderer->stats.material_updates;
                }
            } else {
                const uintptr_t before = (uintptr_t)item->variant->sections;
                status = sulfur_graphics_mesh_update_occurrence_variant(item->variant,instance,i);
                if (status == SULFUR_STATUS_SUCCESS && (uintptr_t)item->variant->sections != before) ++renderer->stats.material_updates;
            }
            if (status != SULFUR_STATUS_SUCCESS) return status;
            item->material_revision = materials;
        }
        item->source = source;
        status = sample_deformation(renderer,i,item,mesh,policy,revision);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        void *visible_occurrences;
        status = reserve(renderer->visible,(size_t)renderer->stats.visible_occurrences+1U,sizeof(*renderer->visible),
            &renderer->visible_capacity,&visible_occurrences);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        renderer->visible = visible_occurrences;
        renderer->visible[renderer->stats.visible_occurrences++] = i;
        if (renderer->upload_budget != 0U && new_uploads >= renderer->upload_budget) {
            upload_limited = true;
            break;
        }
    }
    if (upload_limited) {
        renderer->upload_incomplete = true;
        renderer->items_prepared = false;
        renderer->item_revision = 0U;
        renderer->shadow_ready = false;
        renderer->revision = revision;
        renderer->material_revision = materials;
        renderer->particle_resource_revision = particle_resources;
        renderer->decal_revision = sulfur_scene_instance_decal_revision(instance);
        renderer->policy = policy;
        renderer->prepared = true;
        return SULFUR_STATUS_SUCCESS;
    }
    storage_status = prepare_particle_meshes(renderer, check_meshes);
    if (storage_status != SULFUR_STATUS_SUCCESS) return storage_status;
    storage_status = prepare_decals(renderer);
    if (storage_status != SULFUR_STATUS_SUCCESS) return storage_status;
    if (check_meshes && renderer->stats.meshes != 0) {
        storage_status = retire_scene_meshes(renderer);
        if (storage_status != SULFUR_STATUS_SUCCESS) return storage_status;
    }
    renderer->structure_revision = structure;
    renderer->particle_resource_revision = particle_resources;
    renderer->revision = revision;
    renderer->material_revision = materials;
    renderer->policy = policy;
    renderer->upload_incomplete = false;
    renderer->prepared = true;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_scene_renderer_set_mesh_upload_budget(sulfur_graphics_scene_renderer *renderer,
    uint32_t mesh_uploads)
{
    if (renderer == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    renderer->upload_budget = mesh_uploads;
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_graphics_scene_renderer_mesh_upload_pending(const sulfur_graphics_scene_renderer *renderer)
{
    return renderer != NULL && renderer->upload_incomplete;
}

static struct occurrence_resource *occurrence_resource(const sulfur_graphics_scene_renderer *renderer, uint32_t occurrence)
{
    return &renderer->occurrences[renderer->occurrence_index[occurrence]-1U];
}

static sulfur_graphics_mesh *draw_mesh(const sulfur_graphics_scene_renderer *renderer, uint32_t occurrence)
{
    const struct occurrence_resource *item = occurrence_resource(renderer,occurrence);
    return item->variant != NULL ? item->variant : renderer->meshes[item->mesh];
}

static int draw_order(const void *left, const void *right)
{
    const struct scene_draw_item *a = left, *b = right;
    const bool ordered_a = a->coverage == SULFUR_COVERAGE_BLENDED || a->transmission;
    const bool ordered_b = b->coverage == SULFUR_COVERAGE_BLENDED || b->transmission;
    if (ordered_a != ordered_b) return (int)ordered_a - (int)ordered_b;
    if (ordered_a && a->depth != b->depth) return (a->depth > b->depth) - (a->depth < b->depth);
    if (!ordered_a) {
        if (a->coverage != b->coverage) return (a->coverage > b->coverage) - (a->coverage < b->coverage);
        const bool particle_a = a->particle != 0U;
        const bool particle_b = b->particle != 0U;
        if (particle_a != particle_b) return (int)particle_a - (int)particle_b;
        if (!particle_a) {
            if (a->mesh != b->mesh) return (a->mesh > b->mesh) - (a->mesh < b->mesh);
            if (a->variant != b->variant) return (int)a->variant - (int)b->variant;
            if (a->section != b->section) return (a->section > b->section) - (a->section < b->section);
            if (a->back != b->back) return (int)b->back - (int)a->back;
            const bool shader_a = a->shader != NULL;
            const bool shader_b = b->shader != NULL;
            if (shader_a != shader_b) return (int)shader_a - (int)shader_b;
        }
    }
    if (a->occurrence != b->occurrence) return (a->occurrence > b->occurrence) - (a->occurrence < b->occurrence);
    if (a->section != b->section) return (a->section > b->section) - (a->section < b->section);
    if (a->back != b->back) return (int)b->back - (int)a->back;
    return (a->particle > b->particle) - (a->particle < b->particle);
}

static bool selected_mesh(const sulfur_graphics_scene_renderer *renderer, uint32_t id, uint32_t filter)
{
    return filter == 0U || occurrence_resource(renderer,id)->mesh == filter-1U;
}

static sulfur_vec4f particle_atlas(const sulfur_scene_particle_presentation *presentation,
    const sulfur_scene_particle_sample *sample)
{
    const uint32_t columns = presentation->atlas_columns, rows = presentation->atlas_rows;
    if (columns == 0 || rows == 0) {
        return (sulfur_vec4f){1,1,0,0};
    }
    const uint64_t frames = (uint64_t)columns * rows;
    const long double frame = presentation->atlas_frames_per_second > 0 ?
        fmodl(floorl((long double)sample->age * presentation->atlas_frames_per_second), frames) :
        fminl((long double)sample->age / sample->lifetime * frames, frames - 1);
    const uint64_t index = (uint64_t)frame;
    return (sulfur_vec4f){1.f / columns, 1.f / rows,
        (float)(index % columns) / columns, (float)(index / columns) / rows};
}

static sulfur_status particle_model(const sulfur_scene_particle_sample *sample,
    const sulfur_scene_particle_presentation *presentation, const sulfur_graphics_scene_camera *camera,
    sulfur_mat4d camera_world, sulfur_mat4f *model)
{
    sulfur_mat4d frame = sample->placement;
    frame.m[3] -= camera->origin.x;
    frame.m[7] -= camera->origin.y;
    frame.m[11] -= camera->origin.z;
    sulfur_mat4d rotation;
    sulfur_vec3d direction = {0};
    if (presentation->align_velocity && sulfur_vec3d_length(sample->velocity) > 0) {
        sulfur_mat4d inverse;
        const sulfur_status status = sulfur_transform_inverse_f64(frame, &inverse);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        direction = sulfur_transform_direction_f64(inverse, sample->velocity);
    }
    const bool aligned = sulfur_vec3d_length(direction) > 0;
    if (presentation->mode == SULFUR_SCENE_PARTICLE_MESH) {
        sulfur_status status = sulfur_transform_rotate_axis_f64(sample->spin_axis, sample->rotation, &rotation);
        if (status == SULFUR_STATUS_SUCCESS && aligned) {
            sulfur_quatd orientation;
            sulfur_mat4d alignment;
            status = sulfur_quatd_from_directions((sulfur_vec3d){0,1,0}, direction, &orientation);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_transform_from_quat_f64(orientation, &alignment);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                rotation = sulfur_transform_compose_f64(alignment, rotation);
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    } else {
        const sulfur_vec3d forward = {camera_world.m[2],camera_world.m[6],camera_world.m[10]};
        const sulfur_vec3d up = {camera_world.m[1],camera_world.m[5],camera_world.m[9]};
        const sulfur_vec3d facing = camera->projection.m[15] != 0 ? forward :
            (sulfur_vec3d){camera_world.m[3] - frame.m[3], camera_world.m[7] - frame.m[7], camera_world.m[11] - frame.m[11]};
        const sulfur_vec3d axis = aligned ? direction :
            presentation->mode == SULFUR_SCENE_PARTICLE_AXIS_BILLBOARD ? presentation->billboard_axis : (sulfur_vec3d){0};
        frame = sulfur_transform_face_f64(frame, axis, facing, up);
        rotation = sulfur_transform_rotate_z_f64(sample->rotation);
    }
    const sulfur_mat4d scaled = sulfur_transform_compose_f64(rotation, sulfur_transform_scale_uniform_f64(sample->size));
    return sulfur_transform_relative_f32(sulfur_transform_compose_f64(frame, scaled), (sulfur_vec3d){0}, model);
}

static sulfur_status append_particle_items(sulfur_graphics_scene_renderer *renderer,
    const sulfur_graphics_scene_camera *camera, uint32_t filter, bool unlit)
{
    const sulfur_scene_instance *instance = renderer->instance;
    const sulfur_mat4f clip = sulfur_transform_compose_f32(camera->projection, camera->view);
    sulfur_mat4d camera_world = sulfur_mat4d_identity();
    bool camera_inverted = false;
    renderer->particle_count = 0;
    for (const sulfur_scene_particle_emitter *emitter = sulfur_scene_instance_next_particle_emitter(instance, NULL);
        emitter != NULL; emitter = sulfur_scene_instance_next_particle_emitter(instance, emitter)) {
        const uint32_t count = sulfur_scene_particle_emitter_count(emitter);
        const sulfur_scene_particle_presentation presentation = sulfur_scene_particle_emitter_presentation(emitter);
        if (count == 0 || (filter != 0 && filter - 1 != presentation.mesh)) {
            continue;
        }
        const uint32_t occurrence = sulfur_scene_particle_emitter_occurrence(emitter);
        if (!sulfur_scene_particle_emitter_visible(emitter)) {
            continue;
        }
        if (presentation.mode != SULFUR_SCENE_PARTICLE_MESH && !camera_inverted) {
            const sulfur_status status = sulfur_transform_inverse_f64(sulfur_transform_widen_f32(camera->view), &camera_world);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            camera_inverted = true;
        }
        const sulfur_graphics_mesh *mesh = presentation.mesh == UINT32_MAX ? renderer->particle_billboard :
            renderer->meshes[presentation.mesh];
        const size_t sections = (size_t)mesh->section_count + mesh->back_count;
        if (sections > (SIZE_MAX - renderer->stats.draw_sections) / count ||
            count > SIZE_MAX - renderer->particle_count) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        void *storage;
        sulfur_status status = reserve(renderer->items, renderer->stats.draw_sections + sections * count,
            sizeof(*renderer->items), &renderer->item_capacity, &storage);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        renderer->items = storage;
        status = reserve(renderer->particles, renderer->particle_count + count, sizeof(*renderer->particles),
            &renderer->particle_capacity, &storage);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        renderer->particles = storage;
        for (uint32_t i = 0; i < count; ++i) {
            sulfur_scene_particle_sample sample;
            status = sulfur_scene_particle_emitter_sample(emitter, i, &sample);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            if (sample.size == 0 || sample.color.w == 0) {
                continue;
            }
            struct scene_particle_pose pose = {.mesh = mesh, .unlit = unlit || !presentation.lit ||
                presentation.mode != SULFUR_SCENE_PARTICLE_MESH,
                .style = {sample.color, particle_atlas(&presentation, &sample)},
                .soft = {(float)presentation.soft_min_distance, (float)presentation.soft_max_distance}};
            status = particle_model(&sample, &presentation, camera, camera_world, &pose.model);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            const sulfur_mat4f model_clip = sulfur_transform_compose_f32(clip, pose.model);
            renderer->particles[renderer->particle_count++] = pose;
            for (uint32_t j = 0; j < mesh->section_count; ++j) {
                const graphics_mesh_section *sides[] = {&mesh->sections[j], sulfur_graphics_mesh_back(mesh, j)};
                for (unsigned side = 0; side < 2 && sides[side] != NULL; ++side) {
                    const sulfur_coverage coverage = sample.color.w < 1 || pose.soft.max_distance > 0 ?
                        SULFUR_COVERAGE_BLENDED :
                        sides[side]->material.surface.coverage;
                    const bool transmission = !pose.unlit && graphics_material_transmits(&sides[side]->material);
                    const float depth = coverage == SULFUR_COVERAGE_BLENDED || transmission ?
                        graphics_mesh_projected_depth(model_clip, sides[side]->center) : 0.f;
                    renderer->items[renderer->stats.draw_sections++] = (struct scene_draw_item){
                        .occurrence = occurrence, .section = j, .coverage = coverage, .depth = depth,
                        .back = side != 0, .transmission = transmission, .particle = renderer->particle_count,
                    };
                }
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool occurrence_singular(sulfur_mat4f model)
{
    sulfur_mat3f normals;
    return sulfur_transform_normal_matrix_f32(model, &normals) == SULFUR_STATUS_INVALID_RANGE;
}

static sulfur_status build_items(sulfur_graphics_scene_renderer *renderer, const sulfur_graphics_scene_camera *camera,
    uint32_t filter, bool unlit)
{
    const bool has_emitters = sulfur_scene_instance_next_particle_emitter(renderer->instance, NULL) != NULL;
    if (!has_emitters && renderer->items_prepared && renderer->item_revision == renderer->revision && renderer->item_filter == filter &&
        same_origin(renderer->item_origin,camera->origin) && renderer->item_unlit == unlit &&
        memcmp(&renderer->item_view,&camera->view,sizeof(camera->view)) == 0 &&
        memcmp(&renderer->item_projection,&camera->projection,sizeof(camera->projection)) == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    renderer->items_prepared = false;
    renderer->stats.draw_sections = 0U;
    size_t total = 0U;
    for (uint32_t i = 0U; i < renderer->stats.visible_occurrences; ++i) {
        const uint32_t id = renderer->visible[i];
        if (!selected_mesh(renderer,id,filter)) continue;
        const sulfur_graphics_mesh *mesh = draw_mesh(renderer,id);
        if (mesh->section_count > SIZE_MAX - total ||
            mesh->back_count > SIZE_MAX - total - mesh->section_count) return SULFUR_STATUS_INVALID_RANGE;
        total += mesh->section_count;
        total += mesh->back_count;
    }
    void *items;
    sulfur_status status = reserve(renderer->items,total,sizeof(*renderer->items),&renderer->item_capacity,&items);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    renderer->items = items;
    for (uint32_t i = 0U; i < renderer->stats.visible_occurrences; ++i) {
        const uint32_t id = renderer->visible[i];
        if (!selected_mesh(renderer,id,filter)) continue;
        const sulfur_graphics_mesh *mesh = draw_mesh(renderer,id);
        struct occurrence_resource *resource = occurrence_resource(renderer,id);
        status = sulfur_scene_instance_get_render_transform(renderer->instance,id,camera->origin,&resource->model);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (occurrence_singular(resource->model)) continue;
        const sulfur_mat4f model_clip = sulfur_transform_compose_f32(camera->projection,
            sulfur_transform_compose_f32(camera->view, resource->model));
        size_t binding = shader_lower_bound(renderer, id, 0);
        for (uint32_t j = 0U; j < mesh->section_count; ++j) {
            const sulfur_graphics_shader_material *shader = NULL;
            if (binding < renderer->shader_count && renderer->shaders[binding].occurrence == id &&
                renderer->shaders[binding].section == j) {
                const struct occurrence_shader *entry = &renderer->shaders[binding++];
                if (entry->mesh == resource->mesh) shader = &entry->material;
            }
            const graphics_mesh_section *sides[] = {&mesh->sections[j], sulfur_graphics_mesh_back(mesh, j)};
            for (unsigned side = 0; side < 2 && sides[side] != NULL; ++side) {
                const sulfur_coverage coverage = sides[side]->material.surface.coverage;
                const bool transmission = !unlit && shader == NULL && graphics_material_transmits(&sides[side]->material);
                const float depth = coverage == SULFUR_COVERAGE_BLENDED || transmission ?
                    graphics_mesh_projected_depth(model_clip, sides[side]->center) : 0.f;
                renderer->items[renderer->stats.draw_sections++] = (struct scene_draw_item){
                    .shader = shader, .occurrence = id, .section = j, .mesh = resource->mesh,
                    .coverage = coverage, .depth = depth,
                    .back = side != 0, .transmission = transmission, .variant = resource->variant != NULL,
                };
            }
        }
    }
    status = append_particle_items(renderer, camera, filter, unlit);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (renderer->stats.draw_sections > 1U) {
        qsort(renderer->items, renderer->stats.draw_sections, sizeof(*renderer->items), draw_order);
    }
    renderer->item_revision = renderer->revision;
    renderer->item_filter = filter;
    renderer->item_origin = camera->origin;
    renderer->item_view = camera->view;
    renderer->item_projection = camera->projection;
    renderer->item_unlit = unlit;
    renderer->items_prepared = !has_emitters;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status resolve_lights(sulfur_graphics_scene_renderer *renderer, sulfur_vec3d origin)
{
    const uint64_t revision = sulfur_scene_instance_lighting_revision(renderer->instance);
    if (renderer->lights_prepared && renderer->lighting_revision == revision && same_origin(renderer->light_origin,origin)) {
        return SULFUR_STATUS_SUCCESS;
    }
    renderer->lights_prepared = false;
    renderer->stats.resolved_lights = renderer->stats.unsupported_lights = 0U;
    renderer->has_scoped_lights = false;
    for (uint32_t i = 0U; renderer->asset->light_count != 0U && i < renderer->asset->node_count; ++i) {
        if (!sulfur_scene_occurrence_exists(renderer->asset,i)) continue;
        const sulfur_scene_light *source;
        sulfur_status status = sulfur_scene_instance_get_occurrence_light_description(renderer->instance,i,&source);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (source == NULL || !source->enabled) continue;
        bool visible;
        status = sulfur_scene_instance_get_visible(renderer->instance,i,&visible);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (!visible) continue;
        sulfur_graphics_light light;
        status = sulfur_graphics_scene_light_resolve(renderer->instance,i,source,origin,&light);
        if (status == SULFUR_STATUS_UNSUPPORTED) {
            ++renderer->stats.unsupported_lights;
            if (!light.enabled) continue;
        } else if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        void *lights;
        const size_t index = renderer->stats.resolved_lights;
        status = reserve(renderer->lights,index+1U,sizeof(*renderer->lights),&renderer->light_capacity,&lights);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        renderer->lights = lights;
        const sulfur_scene_light *unrestricted;
        status = sulfur_scene_instance_get_occurrence_light(renderer->instance,i,UINT32_MAX,&unrestricted);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        const bool scoped = unrestricted == NULL;
        renderer->lights[index] = (struct scene_light){light,i,scoped};
        renderer->has_scoped_lights |= scoped;
        ++renderer->stats.resolved_lights;
    }
    renderer->lighting_revision = revision;
    renderer->light_origin = origin;
    renderer->lights_prepared = true;
    ++renderer->stats.light_resolutions;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status environment_lighting(sulfur_graphics_scene_renderer *renderer,
    const sulfur_graphics_scene_draw *draw, sulfur_graphics_lighting *lighting)
{
    const sulfur_scene_environment *source = sulfur_scene_instance_get_environment(renderer->instance);
    sulfur_graphics_environment *environment = draw->prepared_environment;
    if (environment != NULL && environment->lifetime.context != renderer->context) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (source != NULL && source->enabled && environment == NULL && source->source->type != SULFUR_ENVIRONMENT_PREPARED) {
        const sulfur_environment_quality quality = sulfur_environment_resolve_quality(&source->quality);
        if (renderer->environment_source != source->source ||
            memcmp(&renderer->environment_quality,&quality,sizeof(quality)) != 0) {
            sulfur_status status = renderer->environment != NULL ?
                sulfur_graphics_scene_environment_replace(renderer->instance,renderer->environment) :
                sulfur_graphics_scene_environment_create(renderer->context,renderer->instance,&renderer->environment);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            renderer->environment_source = source->source;
            renderer->environment_quality = quality;
        }
        environment = renderer->environment;
    }
    lighting->tone_map = draw->tone_map;
    return sulfur_graphics_scene_environment_lighting(renderer->instance,environment,lighting);
}

static sulfur_status append_casters(sulfur_graphics_scene_renderer *renderer, const sulfur_graphics_scene_draw *draw,
    size_t *total)
{
    *total = 0U;
    for (uint32_t i = 0U; i < renderer->stats.visible_occurrences; ++i) {
        const uint32_t id = renderer->visible[i];
        if (!selected_mesh(renderer,id,draw->mesh_filter)) continue;
        bool cast_shadow;
        const sulfur_status eligibility = sulfur_scene_instance_get_cast_shadow(renderer->instance,id,&cast_shadow);
        if (eligibility != SULFUR_STATUS_SUCCESS) return eligibility;
        if (!cast_shadow) continue;
        const sulfur_graphics_mesh *mesh = draw_mesh(renderer,id);
        const sulfur_mat4f model = occurrence_resource(renderer,id)->model;
        if (occurrence_singular(model)) continue;
        const sulfur_graphics_depth_state depth = sulfur_graphics_mesh_transform_depth(model,draw->depth);
        size_t count;
        sulfur_status status = sulfur_graphics_mesh_shadow_casters(mesh,model,depth,NULL,0U,&count);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (count == 0U) continue;
        if (count > SIZE_MAX - *total) return SULFUR_STATUS_INVALID_RANGE;
        void *casters;
        status = reserve(renderer->casters,*total+count,sizeof(*renderer->casters),&renderer->caster_capacity,&casters);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        renderer->casters = casters;
        status = sulfur_graphics_mesh_shadow_casters(mesh,model,depth,renderer->casters+*total,count,&count);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        const sulfur_graphics_mesh_deformer *deformer = occurrence_resource(renderer,id)->deformer;
        if (deformer != NULL) {
            sulfur_graphics_geometry *geometry = sulfur_deformer_draw_geometry(deformer,mesh);
            if (geometry == NULL) return SULFUR_STATUS_RESOURCE_BUSY;
            for (size_t j = 0; j < count; ++j) renderer->casters[*total+j].geometry = geometry;
        }
        *total += count;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status prepare_shadows(sulfur_graphics_scene_renderer *renderer, const sulfur_graphics_scene_draw *draw,
    sulfur_graphics_lighting *lighting)
{
    renderer->stats.shadow_views = 0U;
    for (size_t i = 0U; i < renderer->stats.resolved_lights; ++i) {
        renderer->lights[i].light.shadow_view_count = 0U;
        renderer->lights[i].light.first_shadow_view = 0U;
    }
    if (draw->shadow_atlas_size == 0U || draw->unlit) return SULFUR_STATUS_SUCCESS;
    const sulfur_graphics_shadow_camera camera = {.view=draw->camera.view,.projection=draw->camera.projection,
        .near_plane=draw->camera.near_plane,.far_plane=draw->camera.far_plane};
    sulfur_graphics_shadow_bounds bounds;
    bool bounds_checked = false, use_bounds = false;
    size_t count = 0U;
    for (size_t i = 0U; i < renderer->stats.resolved_lights; ++i) {
        sulfur_graphics_light *light = &renderer->lights[i].light;
        const bool ambient_only = light->profile.ambient_mode == SULFUR_LIGHT_AMBIENT_INDEPENDENT && light->profile.ambient > 0.f;
        if (!light->shadow_requested || light->shadow_intensity == 0.f || (light->range_limited && light->range == 0.f) ||
            (light->intensity == 0.f && !ambient_only)) continue;
        const size_t views = light->type == SULFUR_LIGHT_POINT ? 6U : 1U;
        if (count+views > 384U) return SULFUR_STATUS_INVALID_RANGE;
        void *array;
        sulfur_status status = reserve(renderer->shadow_views,count+views,sizeof(*renderer->shadow_views),&renderer->shadow_capacity,&array);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        renderer->shadow_views = array;
        memset(renderer->shadow_views+count,0,views*sizeof(*renderer->shadow_views));
        light->first_shadow_view = (uint32_t)count;
        light->shadow_view_count = (uint32_t)views;
        const bool directional = light->type == SULFUR_LIGHT_DIRECTIONAL;
        if (directional && light->shadow_distance == 0.f && !bounds_checked) {
            sulfur_aabbd extent;
            bool found;
            status = renderer->stats.deformers != 0 ? sulfur_scene_deformed_visible_bounds(renderer->instance,&extent,&found) :
                sulfur_scene_instance_visible_bounds(renderer->instance,&extent,&found);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            for (uint32_t v = 0; renderer->shared_mesh_buffers && v < renderer->stats.visible_occurrences; ++v) {
                const uint32_t id = renderer->visible[v];
                const sulfur_graphics_geometry *geometry = draw_mesh(renderer, id)->geometry;
                if (!geometry->shared_buffers) {
                    continue;
                }
                sulfur_mat4d world;
                status = sulfur_scene_instance_get_world_f64(renderer->instance, id, NULL, &world);
                if (status != SULFUR_STATUS_SUCCESS) {
                    return status;
                }
                const float *min = geometry->bounds_min, *max = geometry->bounds_max;
                sulfur_aabbd world_bounds;
                status = sulfur_aabb_transform_f64((sulfur_aabbd){{min[0], min[1], min[2]}, {max[0], max[1], max[2]}},
                    world, &world_bounds);
                if (status != SULFUR_STATUS_SUCCESS) {
                    return status;
                }
                extent = found ? (sulfur_aabbd){
                    {fmin(extent.min.x, world_bounds.min.x), fmin(extent.min.y, world_bounds.min.y), fmin(extent.min.z, world_bounds.min.z)},
                    {fmax(extent.max.x, world_bounds.max.x), fmax(extent.max.y, world_bounds.max.y), fmax(extent.max.z, world_bounds.max.z)},
                } : world_bounds;
                found = true;
            }
            if (found) {
                const sulfur_vec3d delta = sulfur_vec3d_sub(extent.max, extent.min);
                const double diameter = sulfur_vec3d_length(delta);
                const double projection_scale = fmax(1., fmax(fabs(camera.projection.m[0]), fabs(camera.projection.m[5])));
                const double frustum_span = camera.projection.m[15] == 0.f ? camera.far_plane / projection_scale :
                    1. / projection_scale;
                if (diameter > 0. && diameter < frustum_span) {
                    const sulfur_vec3d low = sulfur_vec3d_sub(extent.min, draw->camera.origin);
                    const sulfur_vec3d high = sulfur_vec3d_sub(extent.max, draw->camera.origin);
                    const double pad = diameter * .001;
                    bounds = (sulfur_graphics_shadow_bounds){
                        .min = {(float)(low.x-pad),(float)(low.y-pad),(float)(low.z-pad)},
                        .max = {(float)(high.x+pad),(float)(high.y+pad),(float)(high.z+pad)}};
                    use_bounds = isfinite(bounds.min.x) && isfinite(bounds.min.y) && isfinite(bounds.min.z) &&
                        isfinite(bounds.max.x) && isfinite(bounds.max.y) && isfinite(bounds.max.z) &&
                        bounds.min.x < bounds.max.x && bounds.min.y < bounds.max.y && bounds.min.z < bounds.max.z;
                }
            }
            bounds_checked = true;
        }
        const bool fit_scene = directional && use_bounds && light->shadow_distance == 0.f;
        status = sulfur_graphics_shadow_views(light,directional && !fit_scene ? &camera : NULL,fit_scene ? &bounds : NULL,
            renderer->shadow_views+count,views);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        count += views;
    }
    if (count == 0U) return SULFUR_STATUS_SUCCESS;
    sulfur_status status = sulfur_graphics_shadow_pack(draw->shadow_atlas_size,draw->shadow_atlas_size,renderer->shadow_views,count);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    size_t casters;
    status = append_casters(renderer,draw,&casters);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (renderer->atlas == NULL || renderer->atlas->extent.width != draw->shadow_atlas_size) {
        if (renderer->atlas != NULL && renderer->atlas->offscreen_texture->frame_references != 0U) return SULFUR_STATUS_RESOURCE_BUSY;
        sulfur_graphics_target *new_atlas;
        status = sulfur_graphics_shadow_atlas_create(renderer->context,draw->shadow_atlas_size,draw->shadow_atlas_size,0U,&new_atlas);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        sulfur_graphics_target_destroy(renderer->atlas);
        renderer->atlas = new_atlas;
        renderer->shadow_ready = false;
    }
    const uint64_t hash = sulfur_graphics_shadow_content_hash(renderer->shadow_views,count,renderer->casters,casters);
    const bool shared = renderer->atlas->offscreen_texture->frame_references != 0U;
    if (!shared || !renderer->shadow_ready || renderer->shadow_hash != hash) {
        status = sulfur_graphics_shadow_render(renderer->atlas,renderer->shadow_views,count,renderer->casters,casters);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        renderer->shadow_hash = hash;
        renderer->shadow_ready = true;
    }
    renderer->stats.shadow_views = count;
    lighting->shadow_views = renderer->shadow_views;
    lighting->shadow_view_count = count;
    return sulfur_graphics_target_get_texture(renderer->atlas,&lighting->shadow_atlas);
}

static sulfur_status recipient_lights(const sulfur_graphics_scene_renderer *renderer, const sulfur_graphics_scene_draw *draw,
    uint32_t occurrence, sulfur_graphics_light list[64], size_t *count)
{
    *count = 0U;
    for (size_t i = 0U; i < renderer->stats.resolved_lights; ++i) {
        const struct scene_light *entry = &renderer->lights[i];
        if (entry->scoped) {
            const sulfur_scene_light *source;
            const sulfur_status status = sulfur_scene_instance_get_occurrence_light(renderer->instance,entry->occurrence,occurrence,&source);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            if (source == NULL) continue;
        }
        if (*count == 64U) return SULFUR_STATUS_INVALID_RANGE;
        list[(*count)++] = entry->light;
    }
    if (*count == 0U && draw->fallback_light_count != 0U) {
        memcpy(list,draw->fallback_lights,draw->fallback_light_count*sizeof(*list));
        *count = draw->fallback_light_count;
    }
    if (draw->additional_light_count > 64U - *count) return SULFUR_STATUS_INVALID_RANGE;
    if (draw->additional_light_count != 0U) {
        memcpy(list+*count,draw->additional_lights,draw->additional_light_count*sizeof(*list));
        *count += draw->additional_light_count;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status draw_scene_background(sulfur_graphics_scene_renderer *renderer, sulfur_graphics_target *target,
    const sulfur_graphics_scene_draw *draw, const sulfur_graphics_lighting *lighting)
{
    sulfur_scene_environment background;
    sulfur_status status = sulfur_scene_instance_background(renderer->instance,&background);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_graphics_environment *resource = NULL;
    const sulfur_environment_settings *settings = NULL;
    float exposure = lighting->exposure_ev;
    sulfur_graphics_tone_map tone_map = lighting->tone_map;
    struct scene_backdrop **link = &renderer->backdrops;
    while (*link != NULL) {
        struct scene_backdrop *entry = *link;
        if (entry->revision != 0 && (entry->source != background.source || entry->revision != background.source_revision) &&
            entry->resource->lifetime.frame_references == 0) {
            status = sulfur_graphics_environment_destroy(entry->resource);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            *link = entry->next;
            free(entry);
        } else {
            link = &entry->next;
        }
    }
    if (background.enabled) {
        struct scene_backdrop *entry = renderer->backdrops;
        while (entry != NULL && (entry->source != background.source || entry->revision != background.source_revision))
            entry = entry->next;
        if (entry == NULL) {
            entry = calloc(1,sizeof(*entry));
            if (entry == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            const sulfur_graphics_environment_source source = scene_environment_description(background.source);
            status = sulfur_graphics_environment_create(renderer->context,&source,&background.quality,&entry->resource);
            if (status != SULFUR_STATUS_SUCCESS) {
                free(entry);
                return status;
            }
            entry->source = background.source;
            entry->revision = background.source_revision;
            entry->next = renderer->backdrops;
            renderer->backdrops = entry;
        }
        resource = entry->resource;
        settings = &background.settings;
        exposure = 0;
        tone_map = SULFUR_GRAPHICS_TONE_MAP_NONE;
    } else if (lighting->environment_map != NULL) {
        resource = lighting->environment_map;
        settings = lighting->environment_settings;
    } else {
        sulfur_graphics_environment *prepared = draw->prepared_environment != NULL ? draw->prepared_environment : renderer->environment;
        const sulfur_scene_environment *native = sulfur_scene_instance_get_environment(renderer->instance);
        if (prepared != NULL && prepared->background_only && native != NULL && native->enabled &&
            native->source->type == SULFUR_ENVIRONMENT_BACKDROP) {
            resource = prepared;
            settings = &native->settings;
            exposure = 0;
            tone_map = SULFUR_GRAPHICS_TONE_MAP_NONE;
        }
    }
    return resource == NULL ? SULFUR_STATUS_SUCCESS : sulfur_graphics_draw_environment(target,resource,settings,
        draw->camera.view,draw->camera.projection,exposure,tone_map);
}

static sulfur_status draw_particle_batch(sulfur_graphics_scene_renderer *renderer, sulfur_graphics_target *target,
    const sulfur_graphics_scene_draw *draw, const sulfur_graphics_lighting *lighting, size_t first, size_t *end)
{
    const struct scene_draw_item item = renderer->items[first];
    const struct scene_particle_pose *pose = &renderer->particles[item.particle - 1];
    const graphics_mesh_section *section = item.back ? sulfur_graphics_mesh_back(pose->mesh, item.section) :
        &pose->mesh->sections[item.section];
    const sulfur_coverage coverage = section->material.surface.coverage;
    sulfur_graphics_depth_state depth = sulfur_graphics_mesh_transform_depth(pose->model, draw->depth);
    const bool clockwise = depth.clockwise_front;
    depth.clockwise_front ^= draw->camera.reverse_winding;
    const sulfur_graphics_mesh_draw mesh_draw = {.model = pose->model, .view = draw->camera.view,
        .projection = draw->camera.projection, .lighting = lighting, .disabled_maps = draw->disabled_maps,
        .unlit = pose->unlit, .depth = depth, .soft = pose->soft};
    *end = first + 1;
    while (!item.transmission && *end < renderer->stats.draw_sections && *end - first < 4096) {
        const struct scene_draw_item candidate = renderer->items[*end];
        if (candidate.particle == 0 || candidate.occurrence != item.occurrence || candidate.section != item.section ||
            candidate.back != item.back || candidate.coverage != item.coverage || candidate.transmission) {
            break;
        }
        const struct scene_particle_pose *next = &renderer->particles[candidate.particle - 1];
        if (next->mesh != pose->mesh || next->unlit != pose->unlit || next->soft.min_distance != pose->soft.min_distance ||
            next->soft.max_distance != pose->soft.max_distance ||
            sulfur_graphics_mesh_transform_depth(next->model, draw->depth).clockwise_front != clockwise) {
            break;
        }
        ++*end;
    }
    const size_t count = *end - first;
    void *storage;
    sulfur_status status = reserve(renderer->instance_models, count, sizeof(*renderer->instance_models),
        &renderer->instance_capacity, &storage);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    renderer->instance_models = storage;
    status = reserve(renderer->instance_styles, count, sizeof(*renderer->instance_styles),
        &renderer->instance_style_capacity, &storage);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    renderer->instance_styles = storage;
    for (size_t i = 0; i < count; ++i) {
        const struct scene_particle_pose *sample = &renderer->particles[renderer->items[first + i].particle - 1];
        renderer->instance_models[i] = sample->model;
        renderer->instance_styles[i] = sample->style;
    }
    const size_t batch_start = target->draw_count;
    status = sulfur_graphics_mesh_draw_section(target, pose->mesh, item.section, item.back, NULL, &mesh_draw,
        coverage != item.coverage);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_instances(target, batch_start, renderer->instance_models, renderer->instance_styles,
            (uint32_t)count, draw->camera.view, draw->camera.projection, coverage);
        if (status == SULFUR_STATUS_INVALID_RANGE && count > 1) {
            *end = first + 1;
            status = sulfur_graphics_draw_instances(target, batch_start, renderer->instance_models, renderer->instance_styles,
                1, draw->camera.view, draw->camera.projection, coverage);
        }
    }
    return status;
}

/* Draws the decals over the opaque surfaces they were projected onto, in their configured order. The
   projection pulls their depth slightly toward the camera so they win the depth test against the
   coplanar receivers without writing depth. */
static sulfur_status draw_decals(sulfur_graphics_scene_renderer *renderer, sulfur_graphics_target *target,
    const sulfur_graphics_scene_draw *draw, sulfur_graphics_lighting *lighting, size_t *draw_calls)
{
    sulfur_mat4f projection = draw->camera.projection;
    for (unsigned column = 0; column < 4; ++column) {
        projection.m[8 + column] -= 4e-5f * projection.m[12 + column];
    }
    sulfur_graphics_light resolved[64];
    const sulfur_graphics_lighting base = *lighting;
    for (size_t i = 0; i < renderer->decal_count; ++i) {
        const struct scene_decal_resource *resource = &renderer->decals[i];
        if (!resource->used || resource->empty || resource->mesh == NULL) {
            continue;
        }
        sulfur_graphics_lighting decal_lighting = base;
        decal_lighting.fog = NULL;
        decal_lighting.lights = resolved;
        const uint32_t occurrence = resource->occurrence != UINT32_MAX ? resource->occurrence : 0;
        sulfur_status status = renderer->asset->node_count != 0 ?
            recipient_lights(renderer, draw, occurrence, resolved, &decal_lighting.light_count) : SULFUR_STATUS_SUCCESS;
        if (status != SULFUR_STATUS_SUCCESS) return status;
        const sulfur_vec3d offset = sulfur_vec3d_sub(resource->origin, draw->camera.origin);
        const sulfur_graphics_mesh_draw mesh_draw = {
            .model = sulfur_transform_translation_f32((sulfur_vec3f){(float)offset.x, (float)offset.y, (float)offset.z}),
            .view = draw->camera.view, .projection = projection, .lighting = &decal_lighting,
            .disabled_maps = draw->disabled_maps, .unlit = draw->unlit,
            .depth = {.test = true, .write = false, .cull = SULFUR_GRAPHICS_CULL_NONE}};
        const size_t start = target->draw_count;
        status = sulfur_graphics_mesh_draw_section(target, resource->mesh, 0, false, NULL, &mesh_draw, false);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        *draw_calls += target->draw_count - start;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_scene_renderer_draw(sulfur_graphics_scene_renderer *renderer,
    sulfur_graphics_target *target, const sulfur_graphics_scene_draw *draw)
{
    if (renderer == NULL || target == NULL || draw == NULL || renderer->context != target->context ||
        !target->frame_active || !renderer->prepared || !sulfur_scene_instance_is_evaluated(renderer->instance) ||
        renderer->revision != sulfur_scene_instance_revision(renderer->instance) ||
        renderer->material_revision != sulfur_scene_instance_material_revision(renderer->instance) ||
        renderer->particle_resource_revision != sulfur_scene_instance_particle_resource_revision(renderer->instance) ||
        renderer->decal_revision != sulfur_scene_instance_decal_revision(renderer->instance) ||
        !isfinite(draw->camera.origin.x) || !isfinite(draw->camera.origin.y) || !isfinite(draw->camera.origin.z) ||
        draw->mesh_filter > renderer->asset->mesh_count || draw->additional_light_count > 64U || (draw->additional_light_count != 0U && draw->additional_lights == NULL) ||
        draw->fallback_light_count > 64U || (draw->fallback_light_count != 0U && draw->fallback_lights == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = draw->post_process != NULL ?
        sulfur_graphics_target_set_post_process(target,draw->post_process,draw->grading_lut) : SULFUR_STATUS_SUCCESS;
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = build_items(renderer,&draw->camera,draw->mesh_filter,draw->unlit);
    if (status == SULFUR_STATUS_SUCCESS) status = resolve_lights(renderer,draw->camera.origin);
    sulfur_graphics_lighting lighting = {0};
    if (status == SULFUR_STATUS_SUCCESS) status = environment_lighting(renderer,draw,&lighting);
    if (status == SULFUR_STATUS_SUCCESS) status = prepare_shadows(renderer,draw,&lighting);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const size_t first_draw = target->draw_count, first_aux = target->aux_count;
    size_t mesh_draw_calls = 0;
    if (draw->draw_background) status = draw_scene_background(renderer,target,draw,&lighting);
    uint32_t previous = UINT32_MAX;
    bool resolved_recipient = false;
    sulfur_graphics_light resolved[64];
    sulfur_graphics_fog fog;
    lighting.lights = resolved;
    bool decals_drawn = false;
    for (size_t i = 0U; i < renderer->stats.draw_sections && status == SULFUR_STATUS_SUCCESS; ++i) {
        const struct scene_draw_item item = renderer->items[i];
        const uint32_t id = item.occurrence;
        if (!decals_drawn && (item.coverage == SULFUR_COVERAGE_BLENDED || item.transmission)) {
            decals_drawn = true;
            status = draw_decals(renderer, target, draw, &lighting, &mesh_draw_calls);
            if (status != SULFUR_STATUS_SUCCESS) break;
        }
        if (!resolved_recipient || (previous != id && renderer->has_scoped_lights)) {
            status = recipient_lights(renderer,draw,id,resolved,&lighting.light_count);
            if (status != SULFUR_STATUS_SUCCESS) break;
        }
        if (!resolved_recipient || previous != id) {
            const sulfur_fog *description;
            sulfur_mat4d inverse;
            status = sulfur_scene_instance_fog(renderer->instance,id,&description,&inverse);
            if (status != SULFUR_STATUS_SUCCESS) break;
            lighting.fog = NULL;
            if (description != NULL) {
                fog = (sulfur_graphics_fog){.fog = *description};
                for (unsigned row = 0; row < 3; ++row) {
                    for (unsigned column = 0; column < 3; ++column) {
                        fog.world_to_fog.m[3*row+column] = (float)inverse.m[4*row+column];
                    }
                }
                lighting.fog = &fog;
            }
        }
        previous = id;
        resolved_recipient = true;
        if (item.particle != 0) {
            size_t end;
            const size_t batch_start = target->draw_count;
            status = draw_particle_batch(renderer, target, draw, &lighting, i, &end);
            mesh_draw_calls += target->draw_count - batch_start;
            i = end - 1;
            continue;
        }
        const sulfur_mat4f model = occurrence_resource(renderer,id)->model;
        sulfur_graphics_depth_state depth = sulfur_graphics_mesh_transform_depth(model,draw->depth);
        depth.clockwise_front ^= draw->camera.reverse_winding;
        const sulfur_graphics_mesh_draw mesh_draw = {.model=model,.view=draw->camera.view,.projection=draw->camera.projection,
            .lighting=&lighting,.disabled_maps=draw->disabled_maps,.unlit=draw->unlit,
            .line_width=renderer->asset->nodes[id].line_width,
            .depth=depth,.deformer=occurrence_resource(renderer,id)->deformer};
        const sulfur_graphics_mesh *mesh = draw_mesh(renderer, id);
        size_t end = i + 1;
        if (item.shader == NULL && !item.transmission && item.coverage != SULFUR_COVERAGE_BLENDED && mesh_draw.deformer == NULL &&
            lighting.fog == NULL && !renderer->has_scoped_lights) {
            while (end < renderer->stats.draw_sections && end - i < 4096) {
                const struct scene_draw_item next = renderer->items[end];
                if (next.particle != 0) {
                    break;
                }
                const uint32_t candidate = next.occurrence;
                const struct occurrence_resource *resource = occurrence_resource(renderer, candidate);
                if (next.shader != NULL || next.transmission || next.coverage != item.coverage || next.section != item.section || next.back != item.back ||
                    draw_mesh(renderer, candidate) != mesh || resource->deformer != NULL ||
                    renderer->asset->nodes[candidate].line_width != mesh_draw.line_width ||
                    sulfur_graphics_mesh_transform_depth(resource->model, draw->depth).clockwise_front !=
                        (depth.clockwise_front ^ draw->camera.reverse_winding)) {
                    break;
                }
                const sulfur_fog *description;
                sulfur_mat4d inverse;
                status = sulfur_scene_instance_fog(renderer->instance, candidate, &description, &inverse);
                if (status != SULFUR_STATUS_SUCCESS || description != NULL) {
                    break;
                }
                ++end;
            }
        }
        const size_t batch_start = target->draw_count;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_mesh_draw_section(target, mesh, item.section, item.back, item.shader, &mesh_draw, false);
        }
        if (status == SULFUR_STATUS_SUCCESS && end > i + 1) {
            void *storage;
            status = reserve(renderer->instance_models, end - i, sizeof(*renderer->instance_models),
                &renderer->instance_capacity, &storage);
            if (status == SULFUR_STATUS_SUCCESS) {
                renderer->instance_models = storage;
                for (size_t j = i; j < end; ++j) {
                    renderer->instance_models[j - i] = occurrence_resource(renderer, renderer->items[j].occurrence)->model;
                }
                status = sulfur_graphics_draw_instances(target, batch_start, renderer->instance_models, NULL, (uint32_t)(end - i),
                    draw->camera.view, draw->camera.projection, SULFUR_COVERAGE_BLENDED);
                if (status == SULFUR_STATUS_INVALID_RANGE) {
                    status = SULFUR_STATUS_SUCCESS;
                    end = i + 1;
                }
            }
        }
        mesh_draw_calls += target->draw_count - batch_start;
        i = end - 1;
    }
    if (status == SULFUR_STATUS_SUCCESS && !decals_drawn) {
        status = draw_decals(renderer, target, draw, &lighting, &mesh_draw_calls);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_release_draws_from(target,first_draw);
        target->aux_count = first_aux;
    } else {
        renderer->mesh_draw_calls = mesh_draw_calls;
    }
    return status;
}

sulfur_status sulfur_graphics_scene_renderer_get_mesh_draw_calls(const sulfur_graphics_scene_renderer *renderer,
    size_t *count)
{
    if (renderer == NULL || count == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *count = renderer->mesh_draw_calls;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_scene_renderer_get_stats(const sulfur_graphics_scene_renderer *renderer,
    sulfur_graphics_scene_stats *out)
{
    if (renderer == NULL || out == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_graphics_scene_stats stats = renderer->stats;
    stats.owned_host_bytes = sizeof(*renderer) + renderer->mesh_slots*(sizeof(*renderer->meshes)+
        sizeof(*renderer->mesh_order)+sizeof(*renderer->mesh_revisions)) +
        (renderer->mesh_references != NULL ? renderer->mesh_slots*sizeof(*renderer->mesh_references) : 0) +
        renderer->occurrence_slots*sizeof(*renderer->occurrence_index) +
        renderer->occurrence_capacity*sizeof(*renderer->occurrences) + renderer->visible_capacity*sizeof(*renderer->visible) +
        renderer->shader_capacity*sizeof(*renderer->shaders) +
        renderer->light_capacity*sizeof(*renderer->lights) + renderer->item_capacity*sizeof(*renderer->items) +
        renderer->instance_capacity*sizeof(*renderer->instance_models) +
        renderer->instance_style_capacity*sizeof(*renderer->instance_styles) +
        renderer->particle_capacity*sizeof(*renderer->particles) +
        renderer->caster_capacity*sizeof(*renderer->casters) + renderer->shadow_capacity*sizeof(*renderer->shadow_views);
    for (uint32_t i = 0U; i < renderer->occurrence_count; ++i) {
        stats.owned_host_bytes += 2U*renderer->occurrences[i].pose_bytes;
    }
    for (uint32_t i = 0U; i < stats.meshes; ++i) {
        uint64_t bytes;
        const sulfur_status status = sulfur_graphics_mesh_get_allocation(renderer->meshes[renderer->mesh_order[i]],&bytes);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        const sulfur_graphics_mesh *mesh = renderer->meshes[renderer->mesh_order[i]];
        if (mesh->image_owner == NULL) {
            for (uint32_t j = 0U; j < mesh->image_count; ++j) {
                if (mesh->image_sources[j] == NULL && mesh->images[j] != NULL) {
                    const sulfur_graphics_texture *texture = mesh->images[j];
                    stats.texture_upload_bytes += (uint64_t)texture->width*texture->height*
                        (texture->hdr ? 4U * sizeof(float) : 4U) * (texture->separate_data ? 2U : 1U);
                    if (texture->numeric_mips != NULL) {
                        stats.texture_upload_bytes += (uint64_t)texture->width * texture->height * 4U;
                    }
                    ++stats.textures;
                }
            }
        }
        stats.mesh_device_bytes += bytes;
    }
    if (renderer->particle_billboard != NULL) {
        uint64_t bytes;
        const sulfur_status status = sulfur_graphics_mesh_get_allocation(renderer->particle_billboard, &bytes);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        stats.mesh_device_bytes += bytes;
    }
    if (renderer->environment != NULL) stats.environment_device_bytes = renderer->environment->stats.image_bytes;
    for (const struct scene_backdrop *entry = renderer->backdrops; entry != NULL; entry = entry->next) {
        stats.environment_device_bytes += entry->resource->stats.image_bytes;
        stats.owned_host_bytes += sizeof(*entry);
    }
    if (renderer->atlas != NULL) {
        const sulfur_status status = sulfur_graphics_shadow_atlas_memory(renderer->atlas,&stats.shadow_device_bytes);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    *out = stats;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_scene_renderer_invalidate_shadows(sulfur_graphics_scene_renderer *renderer)
{
    if (renderer == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    renderer->shadow_ready = false;
    return renderer->atlas != NULL ? sulfur_graphics_shadow_invalidate(renderer->atlas,NULL) : SULFUR_STATUS_SUCCESS;
}

static sulfur_status release_renderer_resources(sulfur_graphics_scene_renderer *renderer)
{
    if ((renderer->environment != NULL && renderer->environment->lifetime.frame_references != 0U) ||
        (renderer->atlas != NULL && renderer->atlas->offscreen_texture->frame_references != 0U)) return SULFUR_STATUS_RESOURCE_BUSY;
    for (uint32_t i = 0U; i < renderer->occurrence_count; ++i) {
        if (sulfur_graphics_mesh_deformer_busy(renderer->occurrences[i].deformer)) return SULFUR_STATUS_RESOURCE_BUSY;
    }
    for (const struct scene_backdrop *entry = renderer->backdrops; entry != NULL; entry = entry->next) {
        if (entry->resource->lifetime.frame_references != 0U) return SULFUR_STATUS_RESOURCE_BUSY;
    }
    for (uint32_t i = 0U; i < renderer->stats.meshes; ++i) {
        const sulfur_graphics_mesh *mesh = renderer->meshes[renderer->mesh_order[i]];
        if (mesh->geometry->frame_references != 0U) return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (renderer->particle_billboard != NULL && renderer->particle_billboard->geometry->frame_references != 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    for (size_t i = 0; i < renderer->decal_count; ++i) {
        if (renderer->decals[i].mesh != NULL && renderer->decals[i].mesh->geometry->frame_references != 0U) {
            return SULFUR_STATUS_RESOURCE_BUSY;
        }
    }
    renderer->prepared = false;
    renderer->items_prepared = false;
    sulfur_status result = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0U; i < renderer->occurrence_count; ++i) {
        const sulfur_status status = destroy_occurrence(renderer,&renderer->occurrences[i]);
        if (status == SULFUR_STATUS_DEVICE_LOST) result = status;
        else if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    while (renderer->stats.meshes != 0U) {
        const uint32_t id = renderer->mesh_order[renderer->stats.meshes-1U];
        const sulfur_status status = sulfur_graphics_mesh_destroy(renderer->meshes[id]);
        if (status == SULFUR_STATUS_DEVICE_LOST) result = status;
        else if (status != SULFUR_STATUS_SUCCESS) return status;
        renderer->meshes[id] = NULL;
        --renderer->stats.meshes;
    }
    for (size_t i = 0; i < renderer->decal_count; ++i) {
        if (renderer->decals[i].mesh != NULL) {
            const sulfur_status status = sulfur_graphics_mesh_destroy(renderer->decals[i].mesh);
            if (status == SULFUR_STATUS_DEVICE_LOST) result = status;
            else if (status != SULFUR_STATUS_SUCCESS) return status;
            renderer->decals[i].mesh = NULL;
        }
    }
    renderer->decal_count = 0;
    if (renderer->particle_billboard != NULL) {
        const sulfur_status status = sulfur_graphics_mesh_destroy(renderer->particle_billboard);
        if (status == SULFUR_STATUS_DEVICE_LOST) {
            result = status;
        } else if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        renderer->particle_billboard = NULL;
    }
    if (renderer->environment != NULL) {
        const sulfur_status status = sulfur_graphics_environment_destroy(renderer->environment);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        renderer->environment = NULL;
    }
    while (renderer->backdrops != NULL) {
        struct scene_backdrop *entry = renderer->backdrops;
        const sulfur_status status = sulfur_graphics_environment_destroy(entry->resource);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        renderer->backdrops = entry->next;
        free(entry);
    }
    sulfur_graphics_target_destroy(renderer->atlas);
    --renderer->context->scene_renderer_count;
    release_storage(renderer);
    return result;
}

sulfur_status sulfur_graphics_scene_renderer_destroy(sulfur_graphics_scene_renderer *renderer)
{
    if (renderer == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_graphics_context *context = renderer->context;
    VkResult wait = VK_NOT_READY;
    VkResult *previous = context->release_wait;
    context->release_wait = &wait;
    const sulfur_status status = release_renderer_resources(renderer);
    context->release_wait = previous;
    return status;
}
