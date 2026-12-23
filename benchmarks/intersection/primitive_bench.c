#include "benchmarks/benchmark.h"

#include <sulfur/math.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

enum primitive_kind { BOX, SPHERE, CYLINDER, TORUS, CAPSULE, ELEVATION };

struct primitive_benchmark {
    enum primitive_kind kind;
    uint32_t segments;
    uint32_t vertices, indices, sections;
    float *samples;
    uint64_t input_bytes, output_bytes;
    sulfur_vec3f extent;
    sulfur_primitive_mesh *mesh;
};

static bool primitive_prepare(const bench_config *config, enum primitive_kind kind, void **out,
                              bench_workload_info *info, char *error, size_t error_size)
{
    static const uint32_t resolutions[] = {8U, 32U, 128U, 384U};
    const uint32_t n = resolutions[config->size];
    const uint32_t ring = n + 1U;
    struct primitive_benchmark *bench = calloc(1U, sizeof(*bench));
    if (bench == NULL) {
        snprintf(error, error_size, "benchmark allocation failed");
        return false;
    }
    *bench = (struct primitive_benchmark){.kind = kind, .segments = n, .sections = 1U, .extent = {1, 1, 1}};
    switch (kind) {
        case BOX:
            bench->sections = 6U;
            bench->vertices = 6U * ring * ring;
            bench->indices = 36U * n * n;
            break;
        case SPHERE:
            bench->vertices = ring * (n / 2U + 1U);
            bench->indices = 6U * n * (n / 2U - 1U);
            break;
        case CYLINDER:
            bench->sections = 3U;
            bench->vertices = ring * (n / 2U + 5U);
            bench->indices = 6U * n * (n / 2U + 1U);
            break;
        case TORUS:
            bench->vertices = ring * (n / 2U + 1U);
            bench->indices = 3U * n * n;
            bench->extent = (sulfur_vec3f){3, 1, 3};
            break;
        case CAPSULE:
            bench->vertices = ring * (n / 2U + 2U);
            bench->indices = 3U * n * n;
            bench->extent.y = 2.f;
            break;
        case ELEVATION:
            bench->vertices = ring * ring;
            bench->indices = 6U * n * n;
            bench->extent = (sulfur_vec3f){1, .5f, 1};
            bench->input_bytes = (uint64_t)bench->vertices * sizeof(*bench->samples);
            bench->samples = malloc(bench->input_bytes);
            if (bench->samples == NULL) {
                free(bench);
                snprintf(error, error_size, "elevation sample allocation failed");
                return false;
            }
            for (uint32_t j = 0U; j < ring; ++j) {
                for (uint32_t i = 0U; i < ring; ++i) {
                    bench->samples[j * ring + i] = ((float)i + j) / (2.f * n) - .5f;
                }
            }
            break;
    }
    bench->output_bytes = (uint64_t)bench->vertices * (2U * sizeof(sulfur_vec3f) + sizeof(sulfur_vec2f)) +
        (uint64_t)bench->indices * sizeof(uint32_t) + bench->sections * sizeof(*bench->mesh->sections);
    *info = (bench_workload_info){.primary_work = bench->vertices, .secondary_work = bench->indices / 3U,
                                 .input_host_bytes = bench->input_bytes, .output_host_bytes = bench->output_bytes,
                                 .primary_unit = "vertices/s", .secondary_unit = "triangles/s",
                                 .precision_label = "fp32 geometry"};
    snprintf(info->description, sizeof(info->description), "%u subdivisions, %u vertices, %u triangles",
             n, bench->vertices, bench->indices / 3U);
    *out = bench;
    return true;
}

static bool primitive_init(void *raw, bench_backend_id backend, void **state, bench_init_info *info,
                           char *skip, size_t skip_size)
{
    if (backend != BENCH_BACKEND_NATIVE_SINGLE) {
        snprintf(skip, skip_size, "procedural geometry uses native single-threaded generation");
        return false;
    }
    const struct primitive_benchmark *bench = raw;
    *state = raw;
    *info = (bench_init_info){.host_bytes = sizeof(*bench) + bench->input_bytes,
                             .device_label = "CPU"};
    return true;
}

static bool primitive_run(void *raw, bench_backend_id backend, void *state, bench_run_timing *timing,
                          char *error, size_t error_size)
{
    (void)backend;
    (void)state;
    struct primitive_benchmark *bench = raw;
    const uint32_t n = bench->segments;
    const uint32_t ring = n + 1U;
    const sulfur_primitive_box_description box = {2.f, 2.f, 2.f, n, n, n, SULFUR_BOX_ALL_FACES};
    const sulfur_primitive_elevation_description grid = {.samples = bench->samples, .sample_count = bench->vertices,
        .columns = ring, .rows = ring, .spacing_x = 2.f / n, .spacing_z = 2.f / n, .height_scale = 1.f};
    sulfur_primitive_mesh_destroy(bench->mesh);
    const double start = bench_now_seconds();
    sulfur_status status = SULFUR_STATUS_INVALID_ARGUMENT;
    switch (bench->kind) {
        case BOX:
            status = sulfur_primitive_box(&box, NULL, &bench->mesh);
            break;
        case SPHERE:
            status = sulfur_primitive_sphere(1.f, n, n / 2U, NULL, &bench->mesh);
            break;
        case CYLINDER:
            status = sulfur_primitive_cylinder(1.f, 2.f, n, n / 2U, SULFUR_REVOLVED_ALL_SURFACES, NULL, &bench->mesh);
            break;
        case TORUS:
            status = sulfur_primitive_torus(2.f, 1.f, n, n / 2U, NULL, &bench->mesh);
            break;
        case CAPSULE:
            status = sulfur_primitive_capsule(1.f, 2.f, n, n / 4U, NULL, &bench->mesh);
            break;
        case ELEVATION:
            status = sulfur_primitive_elevation_grid(&grid, NULL, &bench->mesh);
            break;
    }
    const double elapsed = bench_now_seconds() - start;
    *timing = (bench_run_timing){.total_s = elapsed, .compute_host_s = elapsed};
    if (status != SULFUR_STATUS_SUCCESS) {
        snprintf(error, error_size, "primitive generation failed (%d)", status);
        return false;
    }
    return true;
}

static void primitive_verify(void *raw, bench_backend_id backend, void *state, bench_verify_info *out)
{
    (void)backend;
    (void)state;
    const struct primitive_benchmark *bench = raw;
    const sulfur_primitive_mesh *mesh = bench->mesh;
    const sulfur_aabbf box = mesh->geometry.bounds.box;
    const sulfur_vec3f extent = bench->extent;
    const sulfur_vec3f top = sulfur_vec3f_sub(box.max, extent);
    const sulfur_vec3f bottom = sulfur_vec3f_add(box.min, extent);
    double max_error = fmax(sulfur_vec3f_length(top), sulfur_vec3f_length(bottom));
    bool valid = mesh->geometry.vertex_count == bench->vertices && mesh->geometry.index_count == bench->indices &&
        mesh->section_count == bench->sections;
    for (uint32_t i = 0U; i < mesh->geometry.vertex_count; ++i) {
        const sulfur_vec3f p = mesh->positions[i], normal = mesh->normals[i];
        const sulfur_vec2f uv = mesh->texcoords[i];
        const double radial = hypot((double)p.x, p.z);
        double surface = 1.0;
        switch (bench->kind) {
            case BOX: surface = fmax(fmax(fabs(p.x), fabs(p.y)), fabs(p.z)); break;
            case SPHERE: surface = hypot(radial, p.y); break;
            case CYLINDER: surface = fmax(radial, fabs(p.y)); break;
            case TORUS: surface = hypot(radial - 2.0, p.y); break;
            case CAPSULE: surface = hypot(radial, fmax(0.0, fabs(p.y) - 1.0)); break;
            case ELEVATION: surface = 1.0 + p.y - .25 * ((double)p.x - p.z); break;
        }
        const double normal_error = fabs((double)sulfur_vec3f_length(normal) - 1.0);
        valid = valid && isfinite(surface) && isfinite(normal_error) &&
            uv.x >= 0.f && uv.x <= 1.f && uv.y >= 0.f && uv.y <= 1.f;
        max_error = fmax(max_error, fmax(fabs(surface - 1.0), normal_error));
    }
    for (uint32_t i = 0U; i < mesh->geometry.index_count; ++i) {
        valid = valid && mesh->indices[i] < mesh->geometry.vertex_count;
    }
    *out = (bench_verify_info){.passed = valid && max_error < 1e-5, .max_abs_err = max_error};
    const uint64_t retained = sizeof(*mesh) + bench->output_bytes;
    snprintf(out->summary, sizeof(out->summary),
             "bounds, surface, normals, UVs and indices, %llu bytes of geometry, %llu retained bytes",
             (unsigned long long)bench->output_bytes, (unsigned long long)retained);
}

static void primitive_cleanup(void *raw, bench_backend_id backend, void *state)
{
    (void)backend;
    (void)state;
    struct primitive_benchmark *bench = raw;
    sulfur_primitive_mesh_destroy(bench->mesh);
    bench->mesh = NULL;
}

static void primitive_destroy(void *raw)
{
    struct primitive_benchmark *bench = raw;
    free(bench->samples);
    free(bench);
}

#define PRIMITIVE_BENCHMARK(symbol, label, kind) \
    static bool prepare_##symbol(const bench_config *cfg, void **out, bench_workload_info *info, \
                                 char *error, size_t size) \
    { \
        return primitive_prepare(cfg, kind, out, info, error, size); \
    } \
    const bench_descriptor *bench_primitive_##symbol##_descriptor(void) \
    { \
        static const bench_descriptor descriptor = { \
            .name = "primitive-" #symbol, .title = label, .discipline = "Computational Geometry", \
            .size_summary = "small=8, medium=32, large=128, extreme=384 subdivisions", \
            .prepare = prepare_##symbol, .init_backend = primitive_init, .run_once = primitive_run, \
            .verify = primitive_verify, .cleanup_backend = primitive_cleanup, .destroy = primitive_destroy, \
        }; \
        return &descriptor; \
    }

PRIMITIVE_BENCHMARK(box, "Box generation", BOX)
PRIMITIVE_BENCHMARK(sphere, "Sphere generation", SPHERE)
PRIMITIVE_BENCHMARK(cylinder, "Cylinder generation", CYLINDER)
PRIMITIVE_BENCHMARK(torus, "Torus generation", TORUS)
PRIMITIVE_BENCHMARK(capsule, "Capsule generation", CAPSULE)
PRIMITIVE_BENCHMARK(elevation, "Elevation grid generation", ELEVATION)
