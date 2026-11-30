#define _POSIX_C_SOURCE 200809L
#include <sulfur/format/mesh.h>

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static double now(void)
{
    struct timespec time;
    return clock_gettime(CLOCK_MONOTONIC, &time) == 0 ? (double)time.tv_sec + 1e-9 * time.tv_nsec : 0.0;
}

static sulfur_status measure(uint32_t count, bool exact, bool triangles)
{
    sulfur_vec3f *positions = calloc(count, sizeof(*positions));
    sulfur_vec2f *uv = calloc(count, sizeof(*uv));
    uint32_t *uv_indices = calloc(count, sizeof(*uv_indices));
    if (positions == NULL || uv == NULL || uv_indices == NULL) {
        free(positions);
        free(uv);
        free(uv_indices);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0U; i < count; ++i) {
        const uint32_t face = i / 3U;
        const uint32_t repeat = (count / 6U) != 0U ? face % (count / 6U) : 0U;
        positions[i] = (sulfur_vec3f){2.f * (float)(repeat % 1024U) + (i % 3U == 1U),
                                      2.f * (float)(repeat / 1024U) + (i % 3U == 2U), 0};
        uv[i] = (sulfur_vec2f){i % 3U == 1U, i % 3U == 2U};
        uv_indices[i] = 3U * (face / 2U) + i % 3U;
    }
    const sulfur_mesh_build_options options = {.deduplication =
                                                   exact ? SULFUR_MESH_DEDUP_EXACT : SULFUR_MESH_DEDUP_NONE};
    const sulfur_mesh_batch batch = {
        .positions = {.data = positions, .count = count, .byte_count = (size_t)count * sizeof(*positions)},
        .texcoords = {.data = uv,
                      .count = count,
                      .byte_count = (size_t)count * sizeof(*uv),
                      .rate = SULFUR_MESH_ATTRIBUTE_CORNER,
                      .indices = uv_indices,
                      .index_count = count},
        .corner_count = count,
        .topology = triangles ? SULFUR_MESH_INPUT_TRIANGLES : SULFUR_MESH_INPUT_POINTS,
        .material = UINT32_MAX,
    };
    const double start = now();
    sulfur_mesh_builder *builder = NULL;
    sulfur_status status = sulfur_mesh_builder_create(&options, NULL, 0U, NULL, 0U, &builder);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_mesh_builder_append(builder, &batch);
    }
    const double assembled = now();
    sulfur_mesh *mesh = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_mesh_builder_finish(builder, &mesh);
    }
    const double finished = now();
    sulfur_mesh_builder_destroy(builder);
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_mesh_asset *asset = sulfur_mesh_view(mesh);
        const uint32_t generated = asset->vertex_count;
        sulfur_mesh_memory memory;
        status = sulfur_mesh_get_memory(mesh, &memory);
        const double validation = now();
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_mesh_asset_validate(asset, NULL, NULL);
        }
        const double validated = now();
        double normals = 0.0;
        if (triangles && status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_mesh_generate_normals(mesh, SULFUR_MESH_NORMAL_RECALCULATE_FLAT, 0.0, NULL, 0U, NULL);
            normals = now() - validated;
        }
        printf("%9u %9u %-5s   %10.2f %10.2f %10.2f %10.2f %12zu %12zu\n", count, generated,
               exact ? "exact" : "none", 1000.0 * (assembled - start), 1000.0 * (finished - start),
               1000.0 * (validated - validation), 1000.0 * normals, memory.peak_temporary_bytes,
               memory.retained_bytes);
    }
    sulfur_mesh_destroy(mesh);
    free(positions);
    free(uv);
    free(uv_indices);
    return status;
}

static sulfur_status polygons_and_sections(void)
{
    const sulfur_vec3f points[] = {{0, 0, 0}, {2, 0, 0}, {2, 2, 0}, {1, .6f, 0}, {0, 2, 0}};
    const uint32_t polygon_size = 5U;
    const unsigned iterations = 4096U;
    const double started = now();
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (unsigned i = 0U; i < iterations && status == SULFUR_STATUS_SUCCESS; ++i) {
        uint32_t indices[9];
        sulfur_vec3d area;
        status = sulfur_polygon_triangulate_3d_f32(points, polygon_size, indices, &area);
    }
    const double triangulated = now();
    sulfur_mesh_builder *builder = NULL;
    const sulfur_mesh_batch descriptor = {.positions = {.data = points, .byte_count = sizeof(points), .count = 5},
                                          .corner_count = 5,
                                          .topology = SULFUR_MESH_INPUT_POLYGONS,
                                          .polygon_count = 1,
                                          .polygon_sizes = &polygon_size,
                                          .material = UINT32_MAX};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_mesh_builder_create(NULL, NULL, 0U, NULL, 0U, &builder);
    }
    const double sections_start = now();
    for (unsigned i = 0U; i < iterations && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_mesh_batch batch = descriptor;
        batch.section_identity = i;
        status = sulfur_mesh_builder_append(builder, &batch);
    }
    sulfur_mesh *mesh = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_mesh_builder_finish(builder, &mesh);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const double built = now();
        status = sulfur_mesh_combine_sections(mesh);
        printf("%u concave polygons: triangulation %.2f ms, incremental construction %.2f ms, section "
               "validation/merge scan %.2f ms\n",
               iterations, 1000.0 * (triangulated - started), 1000.0 * (built - sections_start),
               1000.0 * (now() - built));
    }
    sulfur_mesh_destroy(mesh);
    sulfur_mesh_builder_destroy(builder);
    return status;
}

int main(void)
{
    puts("   source generated policy  append_ms   total_ms   validate    normals    scratch_B   retained_B");
    const uint32_t sizes[] = {1023U, 131070U, 2097150U};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (unsigned i = 0U; i < sizeof(sizes) / sizeof(sizes[0]) && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = measure(sizes[i], false, i == 0U);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = measure(sizes[i], true, i == 0U);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = polygons_and_sections();
    }
    return status == SULFUR_STATUS_SUCCESS ? EXIT_SUCCESS : EXIT_FAILURE;
}
