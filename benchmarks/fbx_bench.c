#define _POSIX_C_SOURCE 200809L
#include <sulfur/format/fbx.h>
#include <sulfur/graphics_scene.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

typedef struct workload {
    sulfur_scene_mesh mesh;
    sulfur_scene_skin skin;
    sulfur_scene_morph morph;
    sulfur_morph_shape shapes[2];
    sulfur_vec3f *data;
    sulfur_skin_influence *influences;
    uint32_t *indices;
    uint32_t *influence_starts;
    sulfur_mesh_section section;
    sulfur_mesh_material material;
} workload;

static double seconds(void)
{
    struct timespec t;
    return clock_gettime(CLOCK_MONOTONIC,&t) == 0 ? (double)t.tv_sec + (double)t.tv_nsec * 1e-9 : 0.;
}

static void release_workload(workload *w)
{
    free(w->data);
    free(w->influences);
    free(w->indices);
    free(w->influence_starts);
}

static sulfur_status expand(const sulfur_scene_mesh *source, uint32_t multiplier, workload *w)
{
    const uint32_t pattern = source->geometry.vertex_count;
    const uint32_t vertices = pattern * multiplier;
    const uint32_t index_count = source->geometry.index_count * multiplier;
    const uint32_t influences = source->skin->influence_count * multiplier;
    w->data = calloc((size_t)vertices * 4U, sizeof(*w->data));
    w->influences = calloc(influences, sizeof(*w->influences));
    w->indices = calloc(index_count, sizeof(*w->indices));
    w->influence_starts = calloc((size_t)vertices + 1U, sizeof(*w->influence_starts));
    if (w->data == NULL || w->indices == NULL || w->influence_starts == NULL || w->influences == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    uint32_t replicated = 0U;
    for (uint32_t b = 0U; b < multiplier; ++b) {
        const uint32_t first = b * pattern;
        memcpy(w->data + first, source->geometry.positions, (size_t)pattern * sizeof(*w->data));
        memcpy(w->data + vertices + first, source->geometry.normals, (size_t)pattern * sizeof(*w->data));
        for (uint32_t i = 0U; i < 2U; ++i) {
            const sulfur_morph_shape *shape = &source->morphs[0].shapes[i];
            memcpy(w->data + (i + 2U) * vertices + first, shape->positions, (size_t)pattern * sizeof(*w->data));
        }
        for (uint32_t i = 0U; i < pattern; ++i) {
            w->influence_starts[first + i] = replicated;
            const uint32_t begin = source->skin->first_influence[i], end = source->skin->first_influence[i + 1U];
            for (uint32_t j = begin; j < end; ++j) w->influences[replicated++] = source->skin->influences[j];
        }
        const uint32_t count = source->geometry.index_count;
        for (uint32_t i = 0U; i < count; ++i) w->indices[b * count + i] = first + source->geometry.indices[i];
    }
    w->influence_starts[vertices] = replicated;
    w->skin = (sulfur_scene_skin){.joints = source->skin->joints, .joint_count = source->skin->joint_count,
        .first_influence = w->influence_starts, .influences = w->influences, .influence_count = replicated};
    w->section = (sulfur_mesh_section){.topology = SULFUR_MESH_TRIANGLES, .index_count = index_count, .material = 0U};
    w->material = sulfur_mesh_material_default(SULFUR_SHADING_UNLIT);
    for (uint32_t i = 0U; i < 2U; ++i) {
        w->shapes[i] = (sulfur_morph_shape){.weight = source->morphs[0].shapes[i].weight,
            .positions = w->data + (i + 2U) * vertices};
    }
    w->morph = (sulfur_scene_morph){.shapes = w->shapes, .shape_count = 2U,.max_weight = 1.f};
    w->mesh = (sulfur_scene_mesh){.skin = &w->skin,.morphs = &w->morph,.morph_count = 1,
        .geometry = {.positions = w->data,.normals = w->data + vertices,.vertex_count = vertices,
            .indices = w->indices,.index_count = index_count,.sections = &w->section,.section_count = 1, .materials = &w->material, .material_count = 1}};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status measure_deform(sulfur_graphics_context *graphics, const sulfur_scene_asset *source,
    uint32_t node, uint32_t multiplier)
{
    workload w = {0};
    sulfur_scene_instance *instances[2] = {0};
    sulfur_graphics_mesh_deformer *deformers[2] = {0};
    sulfur_graphics_mesh *graphics_mesh = NULL;
    sulfur_scene_node *nodes = calloc(source->node_count, sizeof(*nodes));
    sulfur_status status = nodes == NULL ? SULFUR_STATUS_ALLOCATION_FAILED :
        expand(&source->meshes[source->nodes[node].mesh],multiplier,&w);
    sulfur_scene_asset asset = *source;
    if (status == SULFUR_STATUS_SUCCESS) {
        memcpy(nodes,source->nodes,(size_t)source->node_count * sizeof(*nodes));
        for (uint32_t i = 0; i < source->node_count; ++i) nodes[i].mesh = i == node ? 0U : UINT32_MAX;
        asset.nodes = nodes;
        asset.mesh_count = 1U;
        asset.meshes = &w.mesh;
    }
    sulfur_device *device = NULL;
    sulfur_graphics_get_device(graphics,&device);
    sulfur_memory_stats memory_before = {0}, memory_after = {0};
    sulfur_device_memory_stats(device,&memory_before);
    uint64_t allocated = 0U;
    const double start = seconds();
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_mesh_create(graphics,&w.mesh.geometry,&graphics_mesh);
    const double upload = seconds()-start;
    if (status != SULFUR_STATUS_SUCCESS) fprintf(stderr,"Mesh upload: %s\n",sulfur_status_string(status));
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_mesh_get_allocation(graphics_mesh,&allocated);
    for (size_t i = 0U; i < 2U && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_scene_instance_create(&asset, &instances[i]);
        if (status != SULFUR_STATUS_SUCCESS) fprintf(stderr,"Scene instance: %s\n",sulfur_status_string(status));
        else {
            status = sulfur_graphics_mesh_deformer_create(graphics_mesh,&w.mesh,1U,&deformers[i]);
            if (status != SULFUR_STATUS_SUCCESS) fprintf(stderr,"Deformer %zu: %s\n",i,sulfur_status_string(status));
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) fprintf(stderr,"Cannot prepare the %u-vertex workload: %s\n",
        w.mesh.geometry.vertex_count,sulfur_status_string(status));
    double evaluate = 0., palettes = 0., morph = 0., elapsed[2] = {0,0}, gpu_time = 0., transfer = 0.;
    const unsigned iterations = 12U;
    sulfur_mat4f palette[2];
    sulfur_mat3f normals[2];
    const sulfur_deformation_policy policy[] = {SULFUR_DEFORMATION_CPU,SULFUR_DEFORMATION_VULKAN};
    for (size_t mode = 0; mode < 2U && status == SULFUR_STATUS_SUCCESS; ++mode) {
        status = sulfur_graphics_mesh_deformer_update(deformers[0],instances[0],node,policy[mode],NULL);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_mesh_deformer_update(deformers[1],instances[1],node,policy[mode],NULL);
        if (status != SULFUR_STATUS_SUCCESS) fprintf(stderr,"Cannot warm up execution mode %zu: %s\n",mode,sulfur_status_string(status));
        for (unsigned step = 0U; step < iterations && status == SULFUR_STATUS_SUCCESS; ++step) {
            for (size_t i = 0U; i < 2U && status == SULFUR_STATUS_SUCCESS; ++i) {
                const sulfur_animation_sample sample = {.clip = &source->clips[0], .time = (step + i) / (double)iterations};
                double t = seconds();
                status = sulfur_animation_apply(instances[i],&sample,NULL,0.f);
                evaluate += seconds()-t;
                if (status != SULFUR_STATUS_SUCCESS) { fprintf(stderr,"Animation failed: %s\n",sulfur_status_string(status)); break; }
                t = seconds();
                status = sulfur_scene_skin_palette(instances[i],node,palette,normals,2U);
                palettes += seconds()-t;
                if (status != SULFUR_STATUS_SUCCESS) { fprintf(stderr,"Palette failed: %s\n",sulfur_status_string(status)); break; }
                float weight, factor[2];
                uint32_t shape[2];
                t = seconds();
                status = sulfur_scene_instance_get_morph(instances[i],node,0U,&weight);
                if (status == SULFUR_STATUS_SUCCESS) status = sulfur_morph_sample(&w.morph,weight,shape,factor);
                morph += seconds()-t;
                if (status != SULFUR_STATUS_SUCCESS) break;
                sulfur_compute_timing timing;
                t = seconds();
                status = sulfur_graphics_mesh_deformer_update(deformers[i],instances[i],node,policy[mode],&timing);
                const double duration = seconds()-t;
                elapsed[mode] += duration;
                if (status == SULFUR_STATUS_SUCCESS && mode == 1U && timing.device_time_available) {
                    gpu_time += timing.device_seconds;
                    transfer += fmax(0., duration - timing.complete_host_seconds);
                }
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_device_memory_stats(device,&memory_after);
        const double ms = 1000. / iterations;
        printf("%u vertices per instance, 2 instances\n  upload %.3f ms, mesh %llu bytes, total GPU buffers %llu bytes\n"
            "  combined CPU %.3f ms/frame, Vulkan %.3f ms/frame, device %.3f ms/frame, input preparation %.3f ms/frame\n"
            "  animation %.3f ms/frame, palette %.3f ms/frame, morph factors %.3f ms/frame\n",
            w.mesh.geometry.vertex_count, upload*1000., (unsigned long long)allocated,
            (unsigned long long)(memory_after.allocated_bytes-memory_before.allocated_bytes),
            elapsed[0]*ms,elapsed[1]*ms,gpu_time*ms,transfer*ms,evaluate*ms*.5,palettes*ms*.5,morph*ms*.5);
    }
    for (size_t i=0U;i<2U;++i) {
        if (deformers[i] != NULL) {
            const sulfur_status done = sulfur_graphics_mesh_deformer_destroy(deformers[i]);
            if (status == SULFUR_STATUS_SUCCESS) status = done;
        }
        sulfur_scene_instance_destroy(instances[i]);
    }
    if (graphics_mesh != NULL) {
        const sulfur_status done = sulfur_graphics_mesh_destroy(graphics_mesh);
        if (status == SULFUR_STATUS_SUCCESS) status = done;
    }
    free(nodes);
    release_workload(&w);
    return status;
}

static sulfur_status measure_shared_geometry(sulfur_graphics_context *graphics, const sulfur_scene_mesh *source, uint32_t count, bool common)
{
    const double start = seconds();
    sulfur_scene *scene = NULL;
    sulfur_scene_instance *instance = NULL;
    sulfur_graphics_mesh *mesh = NULL;
    sulfur_graphics_scene_renderer *renderer = NULL;
    sulfur_graphics_target *target = NULL;
    const sulfur_scene_mesh immutable = {.geometry = source->geometry};
    sulfur_status status = sulfur_scene_create(NULL, &scene);
    sulfur_scene_node node = sulfur_scene_node_default();
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_add_mesh(scene, &immutable, &node.mesh);
    uint32_t definition, occurrence;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_add_definition(scene, &node, &definition);
    for (uint32_t i = 0U; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_scene_instantiate(scene, definition, UINT32_MAX, &occurrence);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_create(sulfur_scene_get_asset(scene), &instance);
    const uint32_t submitted = count > 4096U ? 4096U : count;
    const uint32_t across = (uint32_t)ceil(sqrt((double)submitted));
    for (uint32_t i = 0U; i < submitted && status == SULFUR_STATUS_SUCCESS; ++i) {
        const float x = ((float)(i % across) + .5f) * 4.f / (float)across - 2.f;
        const float y = ((float)(i / across) + .5f) * 4.f / (float)across - 2.f;
        const float size = 1.5f / (float)across;
        status = sulfur_scene_instance_set_local(instance, i,
            sulfur_mat4f_multiply(sulfur_transform_translation_f32((sulfur_vec3f){x,y,-3.f}),
                sulfur_transform_scale_f32((sulfur_vec3f){size,size,size})));
    }
    for (uint32_t i = submitted; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_scene_instance_set_visible(instance,i,false);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_update(instance);
    sulfur_scene_stats stats;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_get_stats(instance, &stats);
    const double built = seconds();
    sulfur_device *device = NULL;
    sulfur_memory_stats before, after;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_get_device(graphics, &device);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_device_memory_stats(device, &before);
    const double upload_start = seconds();
    if (status == SULFUR_STATUS_SUCCESS) {
        status = common ? sulfur_graphics_scene_renderer_create(graphics,instance,&renderer) :
            sulfur_graphics_mesh_create(graphics,&source->geometry,&mesh);
    }
    if (status == SULFUR_STATUS_SUCCESS && common) {
        status = sulfur_graphics_scene_renderer_prepare(renderer,SULFUR_DEFORMATION_AUTO);
    }
    const double uploaded = seconds();
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_device_memory_stats(device, &after);
    uint64_t bytes = 0U;
    sulfur_graphics_scene_stats graphics_stats = {0};
    if (status == SULFUR_STATUS_SUCCESS && common) {
        status = sulfur_graphics_scene_renderer_get_stats(renderer,&graphics_stats);
        bytes = graphics_stats.mesh_device_bytes;
    } else if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_mesh_get_allocation(mesh,&bytes);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_offscreen_target_create(graphics, 128U, 128U, &target);
    sulfur_graphics_mesh_draw draw = {.view = sulfur_mat4f_identity(), .unlit = true};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_orthographic_f32(-2.f, 2.f, -2.f, 2.f, .1f, 10.f, &draw.projection);
    }
    const sulfur_graphics_scene_draw scene_draw = {.camera={.view=draw.view,.projection=draw.projection},.unlit=true};
    double sync_seconds = 0., record_seconds = 0.;
    double frame_seconds = 0.;
    const uint32_t repetitions = 4U;
    for (uint32_t frame = 0U; frame < repetitions && status == SULFUR_STATUS_SUCCESS; ++frame) {
        const double frame_start = seconds();
        if (common) status = sulfur_graphics_scene_renderer_prepare(renderer,SULFUR_DEFORMATION_AUTO);
        if (frame != 0U) sync_seconds += seconds()-frame_start;
        if (status != SULFUR_STATUS_SUCCESS) break;
        status = sulfur_graphics_begin(target, 128U, 128U, 1U);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_clear(target, (sulfur_graphics_color){0,0,0,1});
            const double record_start = seconds();
            if (common && status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_scene_renderer_draw(renderer,target,&scene_draw);
            } else {
                for (uint32_t i = 0U; i < submitted && status == SULFUR_STATUS_SUCCESS; ++i) {
                    status = sulfur_graphics_draw_scene_mesh(target,mesh,instance,i,(sulfur_vec3d){0},&draw);
                }
            }
            if (frame != 0U) record_seconds += seconds()-record_start;
            const sulfur_status end = sulfur_graphics_end(target);
            if (status == SULFUR_STATUS_SUCCESS) status = end;
        }
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_target_wait(target);
        if (frame != 0U) frame_seconds += seconds() - frame_start;
    }
    uint8_t pixels[128U * 128U * 4U];
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_target_read_rgba8(target, pixels, sizeof(pixels));
    size_t visible = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        for (size_t i = 0U; i < sizeof(pixels); i += 4U) {
            visible += pixels[i] != 0U || pixels[i + 1U] != 0U || pixels[i + 2U] != 0U;
        }
        if (visible == 0U || stats.mesh_resources != 1U || stats.occurrences != count) {
            status = SULFUR_STATUS_COMPUTE_FAILED;
        }
    }
    const double disposal = seconds();
    sulfur_graphics_target_destroy(target);
    if (mesh != NULL) {
        const sulfur_status end = sulfur_graphics_mesh_destroy(mesh);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    if (renderer != NULL) {
        const sulfur_status end = sulfur_graphics_scene_renderer_destroy(renderer);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);
    if (status == SULFUR_STATUS_SUCCESS) {
        printf("%s: %u occurrences, %u submitted per frame, 1 mesh, %u images, %zu colored pixels\n"
            "  Scene %zu B, runtime %zu B, GPU mesh and images %llu B, %u buffer allocations, %llu B uploaded\n"
            "  prepare %.3f ms, upload %.3f ms, mean warm frame %.3f ms, destroy %.3f ms\n",
            common ? "Common renderer" : "Direct mesh draws",
            count, submitted, source->geometry.image_count, visible, stats.owned_asset_bytes, stats.owned_instance_bytes,
            (unsigned long long)bytes, after.active_allocations - before.active_allocations,
            (unsigned long long)(after.uploaded_bytes - before.uploaded_bytes), (built-start)*1000.,
            (uploaded-upload_start)*1000., frame_seconds*1000./(repetitions-1U), (seconds()-disposal)*1000.);
        printf("  renderer host %zu B, warm sync %.3f ms, CPU draw recording %.3f ms\n",graphics_stats.owned_host_bytes,
            sync_seconds*1000./(repetitions-1U),record_seconds*1000./(repetitions-1U));
        if (common) {
            const uint64_t total_upload = after.uploaded_bytes-before.uploaded_bytes;
            printf("  texture payload %llu B in %u images, geometry upload %llu B\n",
                (unsigned long long)graphics_stats.texture_upload_bytes,graphics_stats.textures,
                (unsigned long long)(total_upload > graphics_stats.texture_upload_bytes ?
                    total_upload-graphics_stats.texture_upload_bytes : 0U));
        }
    }
    return status;
}

static sulfur_status measure_animated_scene(sulfur_graphics_context *graphics, const sulfur_scene_asset *asset)
{
    enum { SIZE = 128U, FRAMES = 12U };
    sulfur_scene_instance *instance = NULL;
    sulfur_graphics_scene_renderer *renderer = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_scene_instance_create(asset,&instance);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_scene_renderer_create(graphics,instance,&renderer);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_offscreen_target_create(graphics,SIZE,SIZE,&target);
    sulfur_graphics_scene_draw draw = {.camera={.view=sulfur_transform_translation_f32((sulfur_vec3f){0,0,-5})},
        .depth={.test=true,.write=true}};
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_transform_perspective_f32(.72f,1.f,.1f,15.f,&draw.camera.projection);
    sulfur_device *device;
    sulfur_memory_stats before = {0};
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_get_device(graphics,&device);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_device_memory_stats(device,&before);
    const sulfur_deformation_policy policies[] = {SULFUR_DEFORMATION_CPU,SULFUR_DEFORMATION_VULKAN};
    for (unsigned mode = 0U; mode < 2U && status == SULFUR_STATUS_SUCCESS; ++mode) {
        double animation = 0., prepare = 0., record = 0., frame_time = 0.;
        for (unsigned i = 0U; i <= FRAMES && status == SULFUR_STATUS_SUCCESS; ++i) {
            const double begin = seconds();
            const sulfur_animation_sample sample = {.clip=&asset->clips[0],.time=(double)i/FRAMES};
            status = sulfur_animation_apply(instance,&sample,NULL,0.f);
            const double animated = seconds();
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_scene_renderer_prepare(renderer,policies[mode]);
            const double prepared = seconds();
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_begin(target,SIZE,SIZE,1U);
            if (status != SULFUR_STATUS_SUCCESS) break;
            status = sulfur_graphics_clear(target,(sulfur_graphics_color){0,0,0,1});
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_scene_renderer_draw(renderer,target,&draw);
            const double recorded = seconds();
            const sulfur_status end = sulfur_graphics_end(target);
            if (status == SULFUR_STATUS_SUCCESS) status = end;
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_target_wait(target);
            if (i != 0U) {
                animation += animated-begin;
                prepare += prepared-animated;
                record += recorded-prepared;
                frame_time += seconds()-begin;
            }
        }
        sulfur_graphics_scene_stats stats;
        sulfur_memory_stats memory;
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_scene_renderer_get_stats(renderer,&stats);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_device_memory_stats(device,&memory);
        if (status == SULFUR_STATUS_SUCCESS) {
            const double ms = 1000./FRAMES;
            printf("Animated FBX renderer %s: %.3f ms animation, %.3f ms synchronization, %.3f ms recording, %.3f ms completed frame\n",
                mode == 0U ? "CPU" : "Vulkan",animation*ms,prepare*ms,record*ms,frame_time*ms);
            printf("  %u meshes, %u deformers, %llu light resolutions, renderer host %zu B, device buffer delta %llu B in %u allocations\n",
                stats.meshes,stats.deformers,(unsigned long long)stats.light_resolutions,stats.owned_host_bytes,
                (unsigned long long)(memory.allocated_bytes-before.allocated_bytes),memory.active_allocations-before.active_allocations);
        }
    }
    sulfur_graphics_target_destroy(target);
    if (renderer != NULL) {
        const sulfur_status end = sulfur_graphics_scene_renderer_destroy(renderer);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    sulfur_scene_instance_destroy(instance);
    return status;
}

int main(int argc, char **argv)
{
    const bool shared = argc == 2 && strcmp(argv[1], "--shared-occurrences") == 0;
    if (argc != 1 && !shared) {
        fputs("Usage: fbx [--shared-occurrences]\n", stderr);
        return 2;
    }
    const char *root = getenv("BUILD_WORKSPACE_DIRECTORY");
    if (root != NULL && chdir(root) != 0) return 1;
    const char *const files[] = {"examples/graphics/fbx_gallery.fbx","examples/graphics/fbx_motion.fbx"};
    sulfur_fbx *fbx = NULL;
    for (size_t i=0U;i<(shared ? 1U : 2U);++i) {
        sulfur_fbx_configuration config;
        sulfur_fbx_configuration_default(&config);
        sulfur_fbx_profile profile;
        config.profile = &profile;
        sulfur_fbx *loaded = NULL;
        const double start = seconds();
        const sulfur_status status = sulfur_fbx_load_file(files[i],&config,NULL,&loaded);
        if (status != SULFUR_STATUS_SUCCESS) {
            sulfur_fbx_destroy(fbx);
            return 1;
        }
        printf("%s  %.3f ms total\n  file %.3f, parse %.3f, geometry %.3f, triangulation %.3f, deduplication %.3f, texture %.3f, bake %.3f ms\n"
            "  parser %zu bytes, retained %zu bytes\n", files[i], (seconds()-start)*1000.,
            profile.file_seconds*1000., profile.parse_seconds*1000.,profile.geometry_seconds*1000.,
            profile.triangulate_seconds*1000.,profile.deduplicate_seconds*1000.,profile.texture_seconds*1000.,
            profile.bake_seconds*1000.,profile.parser_bytes,profile.retained_bytes);
        if (i == 0U) fbx = loaded;
        else sulfur_fbx_destroy(loaded);
    }
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_offscreen_target_create(graphics,16U,16U,&target);
    const sulfur_scene_asset *scene = sulfur_fbx_get_scene(fbx);
    uint32_t panel = 0U;
    while (panel < scene->node_count && strcmp(scene->nodes[panel].name,"Panel") != 0) ++panel;
    if (panel == scene->node_count && status == SULFUR_STATUS_SUCCESS) status = SULFUR_STATUS_INVALID_ARGUMENT;
    if (shared) {
        const uint32_t counts[] = {100U, 1000U, 10000U, 100000U};
        for (size_t i = 0U; i < sizeof(counts)/sizeof(counts[0]) && status == SULFUR_STATUS_SUCCESS; ++i) {
            const sulfur_scene_mesh *source = &scene->meshes[scene->nodes[panel].mesh];
            status = measure_shared_geometry(graphics,source,counts[i],false);
            if (status == SULFUR_STATUS_SUCCESS) status = measure_shared_geometry(graphics,source,counts[i],true);
        }
    } else {
        const uint32_t sizes[] = {32U,1024U,16384U};
        for (size_t i=0U;i<sizeof(sizes)/sizeof(sizes[0]) && status == SULFUR_STATUS_SUCCESS;++i) {
            status = measure_deform(graphics,scene,panel,sizes[i]);
        }
    }
    if (!shared && status == SULFUR_STATUS_SUCCESS && scene->clip_count != 0U) {
        status = measure_animated_scene(graphics,scene);
    }
    struct rusage memory;
    if (getrusage(RUSAGE_SELF,&memory) == 0) printf("Peak host resident memory %ld KiB\n",memory.ru_maxrss);
    if (target != NULL) sulfur_graphics_target_destroy(target);
    if (graphics != NULL) {
        const sulfur_status done = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) status = done;
    }
    sulfur_fbx_destroy(fbx);
    if (status != SULFUR_STATUS_SUCCESS) fprintf(stderr,"FBX benchmark failed: %s\n",sulfur_status_string(status));
    return status == SULFUR_STATUS_SUCCESS ? 0 : 1;
}
