#include "benchmarks/benchmark.h"

#include <sulfur/animation.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

enum scene_workload { MACHINERY, BUILDINGS, DEEP, MIXED, ANIMATED };

struct scene_work {
    enum scene_workload kind;
    uint32_t count;
    sulfur_scene_stats storage;
    double definitions_s, expansion_s, structure_s, creation_s, static_s, incremental_s, shared_s, disposal_s;
    bool verified;
};

static bool prepare(const bench_config *config, enum scene_workload kind, void **out, bench_workload_info *info,
    char *error, size_t error_size)
{
    static const uint32_t counts[] = {100U, 1000U, 10000U, 100000U};
    struct scene_work *work = calloc(1U, sizeof(*work));
    if (work == NULL) {
        snprintf(error, error_size, "scene benchmark allocation failed");
        return false;
    }
    work->kind = kind;
    work->count = counts[config->size];
    *info = (bench_workload_info){.primary_work = work->count, .primary_unit = "occurrences/s",
        .precision_label = "fp32/fp64"};
    snprintf(info->description, sizeof(info->description), "%u resolved occurrences over one immutable mesh", work->count);
    *out = work;
    return true;
}

static bool initialize(void *work, bench_backend_id backend, void **context, bench_init_info *info,
    char *skip, size_t skip_size)
{
    if (backend != BENCH_BACKEND_NATIVE_SINGLE) {
        snprintf(skip, skip_size, "Scene construction and evaluation use native Math");
        return false;
    }
    *context = work;
    *info = (bench_init_info){.device_label = "CPU"};
    return true;
}

static bool run(void *data, bench_backend_id backend, void *context, bench_run_timing *timing,
    char *error, size_t error_size)
{
    (void)backend;
    (void)context;
    struct scene_work *work = data;
    const double start = bench_now_seconds();
    sulfur_scene *scene = NULL;
    sulfur_scene_instance *instance = NULL;
    uint32_t definitions[10], id, edge, last = 0U;
    const bool deep = work->kind == DEEP;
    const bool building = work->kind == BUILDINGS;
    const uint32_t depth = deep ? 10U : building ? 5U : 3U;
    const uint32_t width = deep || building ? 10U : 5U;
    const uint32_t groups = work->count / width;
    sulfur_status status = sulfur_scene_create(NULL, &scene);
    const sulfur_vec3f positions[] = {{0,0,0}, {1,0,0}, {0,1,0}};
    const uint32_t indices[] = {0,1,2};
    const sulfur_mesh_section section = {.topology = SULFUR_MESH_TRIANGLES, .index_count = 3U, .material = UINT32_MAX};
    const sulfur_scene_mesh mesh = {.geometry = {.positions = positions, .vertex_count = 3U, .indices = indices,
        .index_count = 3U, .section_count = 1U, .sections = &section}};
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_add_mesh(scene, &mesh, &id);
    for (uint32_t i = 0U; i < depth && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_scene_node node = sulfur_scene_node_default();
        node.mesh = i == 0U || (!deep && i == 1U) ? UINT32_MAX : id;
        status = sulfur_scene_add_definition(scene, &node, &definitions[i]);
    }
    if (deep) {
        for (uint32_t i = 1U; i < depth && status == SULFUR_STATUS_SUCCESS; ++i) {
            status = sulfur_scene_add_definition_child(scene, definitions[i - 1U], definitions[i], &edge);
        }
    } else if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_add_definition_child(scene, definitions[1], definitions[depth - 1U], &edge);
        const uint32_t repeated = building ? 3U : 2U;
        for (uint32_t i = 0U; i < repeated && status == SULFUR_STATUS_SUCCESS; ++i) {
            status = sulfur_scene_add_definition_child(scene, definitions[0], definitions[1], &edge);
        }
        for (uint32_t i = 0U; building && i < 3U && status == SULFUR_STATUS_SUCCESS; ++i) {
            status = sulfur_scene_add_definition_child(scene, definitions[0], definitions[2U + i % 2U], &edge);
        }
    }
    const double defined = bench_now_seconds();
    for (uint32_t i = 0U; i < groups && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_scene_instantiate(scene, definitions[0], UINT32_MAX, &last);
    }
    const double expanded = bench_now_seconds();
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_add_definition_child(scene, definitions[0], definitions[depth - 1U], &edge);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_remove_definition_child(scene, definitions[0], edge);
        }
    }
    const double modified = bench_now_seconds();
    const sulfur_scene_asset *asset = sulfur_scene_get_asset(scene);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_create(asset, &instance);
    const double created = bench_now_seconds();
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_update(instance);
    work->verified = sulfur_scene_instance_updated_nodes(instance) == 0U;
    const double idle = bench_now_seconds();
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_set_local(instance, last,
            sulfur_transform_translation_f32((sulfur_vec3f){4,0,0}));
    }
    const sulfur_coordinate_system cylindrical = {.kind = SULFUR_COORDINATE_CYLINDRICAL};
    if (status == SULFUR_STATUS_SUCCESS && work->kind == MIXED) {
        const sulfur_scene_placement placement = {.enabled = true, .position = {2,SULFUR_MATH_PI_F64 / 2,0},
            .coordinates = &cylindrical};
        status = sulfur_scene_instance_set_placement(instance, last, &placement);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_update(instance);
    const double incremented = bench_now_seconds();
    if (status == SULFUR_STATUS_SUCCESS && work->kind == ANIMATED) {
        const sulfur_animation_key local_key = {.time = 0, .value = {4,0,0,0}};
        const sulfur_animation_key shared_key = {.time = 0, .value = {0,3,0,0}};
        const sulfur_animation_track tracks[] = {
            {.index = last, .target = SULFUR_ANIMATION_TRANSLATION, .keys = &local_key, .key_count = 1U},
            {.index = definitions[depth - 1U], .scope = SULFUR_ANIMATION_DEFINITION,
                .target = SULFUR_ANIMATION_TRANSLATION, .keys = &shared_key, .key_count = 1U},
        };
        const sulfur_animation_clip clip = {.tracks = tracks, .track_count = 2U};
        const sulfur_animation_sample sample = {.clip = &clip};
        status = sulfur_animation_apply(instance, &sample, NULL, 0);
    } else if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_set_definition_local(instance, definitions[depth - 1U],
            sulfur_transform_translation_f32((sulfur_vec3f){0,3,0}));
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_update(instance);
    }
    const double shared = bench_now_seconds();
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_get_stats(instance, &work->storage);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_mat4d resolved;
        const uint32_t leaf = sulfur_scene_next_occurrence(asset, definitions[depth - 1U], UINT32_MAX);
        status = sulfur_scene_instance_get_world_f64(instance, leaf, &resolved, NULL);
        work->verified &= status == SULFUR_STATUS_SUCCESS && work->storage.occurrences == work->count &&
            work->storage.mesh_resources == 1U && fabs(resolved.m[3] - 4) < 1e-12 &&
            fabs(resolved.m[7] - (work->kind == MIXED ? 5 : 3)) < 1e-12;
    }
    const double dispose = bench_now_seconds();
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);
    const double finish = bench_now_seconds();
    work->definitions_s = defined - start;
    work->expansion_s = expanded - defined;
    work->structure_s = modified - expanded;
    work->creation_s = created - modified;
    work->static_s = idle - created;
    work->incremental_s = incremented - idle;
    work->shared_s = shared - incremented;
    work->disposal_s = finish - dispose;
    *timing = (bench_run_timing){.total_s = finish - start, .compute_host_s = shared - created};
    if (status != SULFUR_STATUS_SUCCESS) {
        snprintf(error, error_size, "scene workload failed (%s)", sulfur_status_string(status));
    }
    return status == SULFUR_STATUS_SUCCESS;
}

static void verify(void *data, bench_backend_id backend, void *context, bench_verify_info *out)
{
    (void)backend;
    (void)context;
    const struct scene_work *work = data;
    *out = (bench_verify_info){.passed = work->verified};
    snprintf(out->summary, sizeof(out->summary),
        "%u definitions, %u instances of nodes, 1 unique mesh (48 B), %zu asset B, %zu runtime B | "
        "ms: def %.3f place %.3f structure %.3f create %.3f idle %.4f update %.3f shared %.3f destroy %.3f",
        work->storage.definitions, work->storage.occurrences, work->storage.owned_asset_bytes,
        work->storage.owned_instance_bytes, 1000 * work->definitions_s, 1000 * work->expansion_s,
        1000 * work->structure_s, 1000 * work->creation_s, 1000 * work->static_s, 1000 * work->incremental_s,
        1000 * work->shared_s, 1000 * work->disposal_s);
}

static void cleanup(void *data, bench_backend_id backend, void *context)
{
    (void)data;
    (void)backend;
    (void)context;
}

#define SCENE_BENCH(symbol, key, heading, kind) \
    static bool prepare_##symbol(const bench_config *config, void **out, bench_workload_info *info, char *error, size_t size) \
    { return prepare(config, kind, out, info, error, size); } \
    const bench_descriptor *bench_scene_##symbol##_descriptor(void) \
    { \
        static const bench_descriptor descriptor = {.name = key, .title = heading, .discipline = "Computational Geometry", \
            .size_summary = "100, 1,000, 10,000 or 100,000 occurrences", .prepare = prepare_##symbol, \
            .init_backend = initialize, .run_once = run, .verify = verify, .cleanup_backend = cleanup, .destroy = free}; \
        return &descriptor; \
    }

SCENE_BENCH(machinery, "shared-machinery", "Repeated machinery", MACHINERY)
SCENE_BENCH(buildings, "shared-buildings", "Repeated building components", BUILDINGS)
SCENE_BENCH(deep, "shared-deep", "Deep repeated Scene hierarchy", DEEP)
SCENE_BENCH(mixed, "shared-mixed", "Mixed-coordinate shared Scene", MIXED)
SCENE_BENCH(animated, "shared-animated", "Shared and independent animation", ANIMATED)
