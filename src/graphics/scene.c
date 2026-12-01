#include <sulfur/graphics_scene.h>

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
    uint64_t pose_revision, material_revision;
    sulfur_deformation_policy policy;
    bool pose_valid;
    sulfur_mat4f model;
};

struct scene_draw_item {
    uint32_t occurrence, section;
    sulfur_coverage coverage;
    float depth;
    bool back;
};

struct scene_light {
    sulfur_graphics_light light;
    uint32_t occurrence;
    bool scoped;
};

struct sulfur_graphics_scene_renderer {
    sulfur_graphics_context *context;
    const sulfur_scene_instance *instance;
    const sulfur_scene_asset *asset;
    sulfur_graphics_mesh **meshes;
    uint32_t *mesh_order;
    struct occurrence_resource *occurrences;
    uint32_t *occurrence_index, *visible;
    uint32_t occurrence_count;
    size_t occurrence_capacity, visible_capacity;
    struct scene_light *lights;
    size_t light_capacity;
    struct scene_draw_item *items;
    size_t item_capacity;
    sulfur_graphics_shadow_caster *casters;
    size_t caster_capacity;
    sulfur_graphics_target *atlas;
    sulfur_graphics_shadow_view *shadow_views;
    size_t shadow_capacity;
    sulfur_graphics_environment *environment;
    const sulfur_environment_source *environment_source;
    sulfur_environment_quality environment_quality;
    uint64_t revision, lighting_revision, shadow_hash;
    sulfur_vec3d light_origin, item_origin;
    sulfur_mat4f item_view;
    uint64_t item_revision;
    uint32_t item_filter;
    sulfur_deformation_policy policy;
    sulfur_graphics_scene_stats stats;
    bool prepared, lights_prepared, shadow_ready, has_scoped_lights, items_prepared;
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
    free(renderer->shadow_views);
    free(renderer->casters);
    free(renderer->items);
    free(renderer->lights);
    free(renderer->occurrence_index);
    free(renderer->visible);
    free(renderer->occurrences);
    free(renderer->mesh_order);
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
    if (asset->mesh_count != 0U) {
        renderer->meshes = calloc(asset->mesh_count,sizeof(*renderer->meshes));
        renderer->mesh_order = calloc(asset->mesh_count,sizeof(*renderer->mesh_order));
    }
    if (asset->node_count != 0U) {
        renderer->occurrence_index = calloc(asset->node_count,sizeof(*renderer->occurrence_index));
    }
    if ((asset->mesh_count != 0U && (renderer->meshes == NULL || renderer->mesh_order == NULL)) ||
        (asset->node_count != 0U && renderer->occurrence_index == NULL)) {
        release_storage(renderer);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    ++context->scene_renderer_count;
    *out = renderer;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_scene_camera_prepare(const sulfur_scene_instance *instance, uint32_t occurrence,
    float aspect, sulfur_graphics_scene_camera *out)
{
    if (out == NULL || !isfinite(aspect) || aspect <= 0.f || !sulfur_scene_instance_is_evaluated(instance)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(instance);
    uint32_t index;
    sulfur_status status = sulfur_scene_instance_get_associations(instance,occurrence,NULL,&index,NULL);
    if (status != SULFUR_STATUS_SUCCESS || index >= asset->camera_count) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_scene_camera *camera = &asset->cameras[index];
    sulfur_mat4d world;
    status = sulfur_scene_instance_get_world_f64(instance,occurrence,&world,NULL);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const sulfur_vec3f f = camera->forward, u = camera->up;
    const sulfur_vec3d forward = f.x == 0.f && f.y == 0.f && f.z == 0.f ?
        (sulfur_vec3d){0,0,-1} : (sulfur_vec3d){f.x,f.y,f.z};
    const sulfur_vec3d vertical = u.x == 0.f && u.y == 0.f && u.z == 0.f ?
        (sulfur_vec3d){0,1,0} : (sulfur_vec3d){u.x,u.y,u.z};
    sulfur_vec3d direction, right, up;
    status = sulfur_vec3d_normalize(sulfur_transform_direction_f64(world,forward),&direction);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = sulfur_vec3d_normalize(sulfur_vec3d_cross(direction,sulfur_transform_direction_f64(world,vertical)),&right);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    up = sulfur_vec3d_cross(right,direction);
    sulfur_graphics_scene_camera result = {.origin={world.m[3],world.m[7],world.m[11]},
        .view={{(float)right.x,(float)right.y,(float)right.z,0, (float)up.x,(float)up.y,(float)up.z,0,
            (float)-direction.x,(float)-direction.y,(float)-direction.z,0, 0,0,0,1}},
        .near_plane=camera->near_plane,.far_plane=camera->far_plane};
    if (camera->orthographic) {
        const float half_height = .5f*camera->orthographic_size.y;
        const float half_width = (camera->orthographic_size.x > 0.f ? .5f*camera->orthographic_size.x :
            half_height*(camera->aspect > 0.f ? camera->aspect : aspect));
        const float width = fmaxf(half_width,half_height*aspect);
        const float height = fmaxf(half_height,half_width/aspect);
        status = sulfur_transform_orthographic_f32(-width,width,-height,height,camera->near_plane,camera->far_plane,
            &result.projection);
    } else {
        float fov = camera->vertical_fov;
        if (camera->minimum_fov && aspect < 1.f) fov = 2.f*atanf(tanf(.5f*fov)/aspect);
        status = sulfur_transform_perspective_f32(fov,aspect,camera->near_plane,camera->far_plane,&result.projection);
    }
    if (status == SULFUR_STATUS_SUCCESS) *out = result;
    return status;
}

static sulfur_status upload_mesh(sulfur_graphics_scene_renderer *renderer, uint32_t id)
{
    const sulfur_mesh_asset *asset = &renderer->asset->meshes[id].geometry;
    sulfur_graphics_mesh *owner = NULL;
    for (uint32_t i = 0U; i < renderer->stats.meshes && asset->image_count != 0U; ++i) {
        sulfur_graphics_mesh *candidate = renderer->meshes[renderer->mesh_order[i]];
        if (candidate->image_owner == NULL && sulfur_graphics_mesh_images_match(candidate,asset)) {
            owner = candidate;
            break;
        }
    }
    sulfur_graphics_mesh **mesh = &renderer->meshes[id];
    const sulfur_status status = owner != NULL ? sulfur_graphics_mesh_create_with_shared_images(owner,asset,mesh) :
        sulfur_graphics_mesh_create_reusing_images(renderer->context,asset,renderer->meshes,renderer->asset->mesh_count,mesh);
    if (status == SULFUR_STATUS_SUCCESS) {
        renderer->mesh_order[renderer->stats.meshes++] = id;
        ++renderer->stats.mesh_uploads;
    }
    return status;
}

static sulfur_status destroy_occurrence(sulfur_graphics_scene_renderer *renderer, struct occurrence_resource *item)
{
    sulfur_status result = SULFUR_STATUS_SUCCESS;
    if (item->deformer != NULL) {
        const sulfur_status status = sulfur_graphics_mesh_deformer_destroy(item->deformer);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        --renderer->stats.deformers;
        item->deformer = NULL;
    }
    if (item->variant != NULL) {
        const sulfur_status status = sulfur_graphics_mesh_destroy(item->variant);
        if (status != SULFUR_STATUS_SUCCESS && status != SULFUR_STATUS_DEVICE_LOST) return status;
        result = status;
        --renderer->stats.material_variants;
        item->variant = NULL;
    }
    free(item->pose);
    free(item->sample);
    *item = (struct occurrence_resource){0};
    return result;
}

static sulfur_status sample_deformation(sulfur_graphics_scene_renderer *renderer, uint32_t occurrence,
    struct occurrence_resource *item, sulfur_graphics_mesh *mesh, sulfur_deformation_policy policy, uint64_t revision)
{
    const sulfur_scene_mesh *source = item->source;
    const uint32_t joints = source->skin != NULL ? source->skin->joint_count : 0U;
    if (source->morph_count == 0U && joints == 0U) return SULFUR_STATUS_SUCCESS;
    if (item->pose_valid && item->pose_revision == revision && item->policy == policy) return SULFUR_STATUS_SUCCESS;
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
    if (!item->pose_valid || item->policy != policy || memcmp(item->pose,item->sample,item->pose_bytes) != 0) {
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
    item->pose_revision = revision;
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
    if (renderer->prepared && renderer->revision == revision && renderer->policy == policy) return SULFUR_STATUS_SUCCESS;
    renderer->prepared = false;
    renderer->stats.visible_occurrences = 0U;
    for (uint32_t i = 0U; i < renderer->asset->node_count; ++i) {
        const sulfur_scene_mesh *source = sulfur_scene_node_mesh(instance,i);
        if (source == NULL || source->geometry.vertex_count == 0U || source->geometry.index_count == 0U ||
            source->geometry.section_count == 0U) {
            source = NULL;
        }
        uint32_t slot = renderer->occurrence_index[i];
        struct occurrence_resource *item = slot != 0U ? &renderer->occurrences[slot-1U] : NULL;
        const bool changed = item == NULL || item->source != source;
        if (item != NULL && changed) {
            const sulfur_status status = destroy_occurrence(renderer,item);
            if (status != SULFUR_STATUS_SUCCESS) return status;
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
            *item = (struct occurrence_resource){0};
        }
        const uint32_t mesh_id = (uint32_t)(source - renderer->asset->meshes);
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        if (renderer->meshes[mesh_id] == NULL) {
            status = upload_mesh(renderer,mesh_id);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        sulfur_graphics_mesh *mesh = renderer->meshes[mesh_id];
        if (changed || item->material_revision != materials) {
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
    }
    renderer->revision = revision;
    renderer->policy = policy;
    renderer->prepared = true;
    return SULFUR_STATUS_SUCCESS;
}

static struct occurrence_resource *occurrence_resource(const sulfur_graphics_scene_renderer *renderer, uint32_t occurrence)
{
    return &renderer->occurrences[renderer->occurrence_index[occurrence]-1U];
}

static sulfur_graphics_mesh *draw_mesh(const sulfur_graphics_scene_renderer *renderer, uint32_t occurrence)
{
    const struct occurrence_resource *item = occurrence_resource(renderer,occurrence);
    return item->variant != NULL ? item->variant : renderer->meshes[item->source-renderer->asset->meshes];
}

static int draw_order(const void *left, const void *right)
{
    const struct scene_draw_item *a = left, *b = right;
    if (a->coverage != b->coverage) return (a->coverage > b->coverage) - (a->coverage < b->coverage);
    if (a->coverage == SULFUR_COVERAGE_BLENDED && a->depth != b->depth) return (a->depth > b->depth) - (a->depth < b->depth);
    if (a->occurrence != b->occurrence) return (a->occurrence > b->occurrence) - (a->occurrence < b->occurrence);
    if (a->section != b->section) return (a->section > b->section) - (a->section < b->section);
    return (int)b->back - (int)a->back;
}

static bool selected_mesh(const sulfur_graphics_scene_renderer *renderer, uint32_t id, uint32_t filter)
{
    return filter == 0U || (uint32_t)(occurrence_resource(renderer,id)->source-renderer->asset->meshes) == filter-1U;
}

static sulfur_status build_items(sulfur_graphics_scene_renderer *renderer, const sulfur_graphics_scene_camera *camera,
    uint32_t filter)
{
    if (renderer->items_prepared && renderer->item_revision == renderer->revision && renderer->item_filter == filter &&
        same_origin(renderer->item_origin,camera->origin) && memcmp(&renderer->item_view,&camera->view,sizeof(camera->view)) == 0) {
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
        status = sulfur_scene_instance_get_render_transform(renderer->instance,id,camera->origin,&occurrence_resource(renderer,id)->model);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        const sulfur_mat4f model_view = sulfur_transform_compose_f32(camera->view,occurrence_resource(renderer,id)->model);
        for (uint32_t j = 0U; j < mesh->section_count; ++j) {
            const graphics_mesh_section *sides[] = {&mesh->sections[j], sulfur_graphics_mesh_back(mesh, j)};
            for (unsigned side = 0; side < 2 && sides[side] != NULL; ++side) {
                const sulfur_coverage coverage = sides[side]->material.surface.coverage;
                float depth = 0.f;
                if (coverage == SULFUR_COVERAGE_BLENDED) {
                    sulfur_vec3f center;
                    status = sulfur_transform_point_f32(model_view,sides[side]->center,&center);
                    if (status != SULFUR_STATUS_SUCCESS) return status;
                    depth = center.z;
                }
                renderer->items[renderer->stats.draw_sections++] = (struct scene_draw_item){id,j,coverage,depth,side != 0};
            }
        }
    }
    if (total > 1U) qsort(renderer->items,total,sizeof(*renderer->items),draw_order);
    renderer->item_revision = renderer->revision;
    renderer->item_filter = filter;
    renderer->item_origin = camera->origin;
    renderer->item_view = camera->view;
    renderer->items_prepared = true;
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
            status = sulfur_scene_instance_visible_bounds(renderer->instance, &extent, &found);
            if (status != SULFUR_STATUS_SUCCESS) return status;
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

sulfur_status sulfur_graphics_scene_renderer_draw(sulfur_graphics_scene_renderer *renderer,
    sulfur_graphics_target *target, const sulfur_graphics_scene_draw *draw)
{
    if (renderer == NULL || target == NULL || draw == NULL || renderer->context != target->context ||
        !target->frame_active || !renderer->prepared || !sulfur_scene_instance_is_evaluated(renderer->instance) ||
        renderer->revision != sulfur_scene_instance_revision(renderer->instance) ||
        !isfinite(draw->camera.origin.x) || !isfinite(draw->camera.origin.y) || !isfinite(draw->camera.origin.z) ||
        draw->mesh_filter > renderer->asset->mesh_count || draw->additional_light_count > 64U || (draw->additional_light_count != 0U && draw->additional_lights == NULL) ||
        draw->fallback_light_count > 64U || (draw->fallback_light_count != 0U && draw->fallback_lights == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = build_items(renderer,&draw->camera,draw->mesh_filter);
    if (status == SULFUR_STATUS_SUCCESS) status = resolve_lights(renderer,draw->camera.origin);
    sulfur_graphics_lighting lighting = {0};
    if (status == SULFUR_STATUS_SUCCESS) status = environment_lighting(renderer,draw,&lighting);
    if (status == SULFUR_STATUS_SUCCESS) status = prepare_shadows(renderer,draw,&lighting);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const size_t first_draw = target->draw_count, first_aux = target->aux_count;
    if (draw->draw_background && lighting.environment_map != NULL) {
        status = sulfur_graphics_draw_environment(target,lighting.environment_map,lighting.environment_settings,
            draw->camera.view,draw->camera.projection,lighting.exposure_ev,lighting.tone_map);
    }
    uint32_t previous = UINT32_MAX;
    sulfur_graphics_light resolved[64];
    lighting.lights = resolved;
    for (size_t i = 0U; i < renderer->stats.draw_sections && status == SULFUR_STATUS_SUCCESS; ++i) {
        const struct scene_draw_item item = renderer->items[i];
        const uint32_t id = item.occurrence;
        if (previous == UINT32_MAX || (previous != id && renderer->has_scoped_lights)) {
            status = recipient_lights(renderer,draw,id,resolved,&lighting.light_count);
            if (status != SULFUR_STATUS_SUCCESS) break;
        }
        previous = id;
        const sulfur_mat4f model = occurrence_resource(renderer,id)->model;
        const sulfur_graphics_mesh_draw mesh_draw = {.model=model,.view=draw->camera.view,.projection=draw->camera.projection,
            .lighting=&lighting,.disabled_maps=draw->disabled_maps,.unlit=draw->unlit,
            .depth=sulfur_graphics_mesh_transform_depth(model,draw->depth),.deformer=occurrence_resource(renderer,id)->deformer};
        status = sulfur_graphics_mesh_draw_section(target,draw_mesh(renderer,id),item.section,item.back,&mesh_draw);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_release_draws_from(target,first_draw);
        target->aux_count = first_aux;
    }
    return status;
}

sulfur_status sulfur_graphics_scene_renderer_get_stats(const sulfur_graphics_scene_renderer *renderer,
    sulfur_graphics_scene_stats *out)
{
    if (renderer == NULL || out == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_graphics_scene_stats stats = renderer->stats;
    stats.owned_host_bytes = sizeof(*renderer) + renderer->asset->mesh_count*(sizeof(*renderer->meshes)+sizeof(*renderer->mesh_order)) +
        renderer->asset->node_count*sizeof(*renderer->occurrence_index) +
        renderer->occurrence_capacity*sizeof(*renderer->occurrences) + renderer->visible_capacity*sizeof(*renderer->visible) +
        renderer->light_capacity*sizeof(*renderer->lights) + renderer->item_capacity*sizeof(*renderer->items) +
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
                if (mesh->image_sources[j] == NULL) {
                    const sulfur_graphics_texture *texture = mesh->images[j];
                    stats.texture_upload_bytes += (uint64_t)texture->width*texture->height*
                        (texture->hdr ? 4U * sizeof(float) : 4U) * (texture->separate_data ? 2U : 1U);
                    ++stats.textures;
                }
            }
        }
        stats.mesh_device_bytes += bytes;
    }
    if (renderer->environment != NULL) stats.environment_device_bytes = renderer->environment->stats.image_bytes;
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

sulfur_status sulfur_graphics_scene_renderer_destroy(sulfur_graphics_scene_renderer *renderer)
{
    if (renderer == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if ((renderer->environment != NULL && renderer->environment->lifetime.frame_references != 0U) ||
        (renderer->atlas != NULL && renderer->atlas->offscreen_texture->frame_references != 0U)) return SULFUR_STATUS_RESOURCE_BUSY;
    for (uint32_t i = 0U; i < renderer->occurrence_count; ++i) {
        if (sulfur_graphics_mesh_deformer_busy(renderer->occurrences[i].deformer)) return SULFUR_STATUS_RESOURCE_BUSY;
    }
    for (uint32_t i = 0U; i < renderer->stats.meshes; ++i) {
        const sulfur_graphics_mesh *mesh = renderer->meshes[renderer->mesh_order[i]];
        if (mesh->geometry->frame_references != 0U) return SULFUR_STATUS_RESOURCE_BUSY;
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
    if (renderer->environment != NULL) {
        const sulfur_status status = sulfur_graphics_environment_destroy(renderer->environment);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    sulfur_graphics_target_destroy(renderer->atlas);
    --renderer->context->scene_renderer_count;
    release_storage(renderer);
    return result;
}
