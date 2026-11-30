#define _POSIX_C_SOURCE 200809L
#include <sulfur/format/mesh.h>
#include <sulfur/format/x3d_static_scene.h>
#include <sulfur/graphics_scene.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

static int compare_duration(const void *left, const void *right)
{
    const double a = *(const double *)left, b = *(const double *)right;
    return (a > b) - (a < b);
}

static sulfur_status indexed_mesh_phases(const sulfur_mesh_asset *asset)
{
    enum { SAMPLES = 5 };
    for (unsigned attributes = 0; attributes < 2; ++attributes) {
        const uint32_t count = asset->vertex_count;
        const sulfur_mesh_batch batch = {
            .positions = {.data = asset->positions, .count = count, .byte_count = count * sizeof(*asset->positions)},
            .texcoords = attributes ? (sulfur_mesh_attribute){.data = asset->texcoords, .count = count,
                .byte_count = count * sizeof(*asset->texcoords)} : (sulfur_mesh_attribute){0},
            .colors = attributes ? (sulfur_mesh_attribute){.data = asset->colors, .count = count,
                .byte_count = count * sizeof(*asset->colors)} : (sulfur_mesh_attribute){0},
            .vertices = asset->indices, .corner_count = asset->index_count,
            .topology = SULFUR_MESH_INPUT_TRIANGLES, .material = UINT32_MAX};
        const sulfur_mesh_build_options options = {.deduplication = SULFUR_MESH_DEDUP_NONE};
        sulfur_mesh *mesh = NULL;
        double samples[SAMPLES];
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        for (unsigned run = 0; run <= SAMPLES && status == SULFUR_STATUS_SUCCESS; ++run) {
            sulfur_mesh_destroy(mesh);
            const double start = now();
            status = sulfur_mesh_build(&batch, &options, NULL, 0, NULL, 0, &mesh);
            if (run != 0) samples[run - 1] = (now() - start) * 1000;
        }
        if (status == SULFUR_STATUS_SUCCESS && attributes) {
            const double dedup_start = now();
            status = sulfur_mesh_deduplicate(mesh, SULFUR_MESH_DEDUP_EXACT, 0, NULL);
            const double dedup_ms = (now() - dedup_start) * 1000;
            if (status == SULFUR_STATUS_SUCCESS) {
                const double normal_start = now();
                status = sulfur_mesh_generate_normals(mesh, SULFUR_MESH_NORMAL_RECALCULATE_SMOOTH, .8,
                    NULL, 0, NULL);
                const double normal_ms = (now() - normal_start) * 1000;
                printf("Independent mesh passes: dedup %.2f ms, smooth normals %.2f ms\n", dedup_ms, normal_ms);
            }
        }
        sulfur_mesh_destroy(mesh);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        qsort(samples, SAMPLES, sizeof(*samples), compare_duration);
        printf("%s triangle build (dedup and normals disabled): %.2f ms median\n",
            attributes ? "Positions, UV and colors" : "Positions only", samples[SAMPLES / 2]);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status indexed_mesh_upload(const sulfur_x3d *model)
{
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(model);
    sulfur_graphics_context *context = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_scene_instance *instance = NULL;
    sulfur_graphics_scene_renderer *renderer = NULL;
    sulfur_status status = sulfur_scene_instance_create(asset, &instance);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_x3d_select_viewpoint(model, instance, 0);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_context_create(&context);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(context, 16, 16, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_scene_renderer_create(context, instance, &renderer);
    }
    const double start = now();
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_scene_renderer_prepare(renderer, SULFUR_DEFORMATION_AUTO);
    }
    const double upload_ms = (now() - start) * 1000;
    sulfur_graphics_scene_stats stats;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_scene_renderer_get_stats(renderer, &stats);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_mesh_asset *geometry = &asset->meshes[0].geometry;
        const size_t vertices = (size_t)geometry->vertex_count * SULFUR_GRAPHICS_VERTEX_STRIDE;
        const size_t indices = (size_t)geometry->index_count * sizeof(*geometry->indices);
        printf("Graphics prepare %.2f ms; %llu upload for 2 occurrences; vertex %zu B, index %zu B, device %llu B\n",
            upload_ms, (unsigned long long)stats.mesh_uploads, vertices, indices, (unsigned long long)stats.mesh_device_bytes);
        if (stats.mesh_uploads != 1 || stats.visible_occurrences != 2) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (renderer != NULL) {
        const sulfur_status cleanup = sulfur_graphics_scene_renderer_destroy(renderer);
        if (status == SULFUR_STATUS_SUCCESS) status = cleanup;
    }
    sulfur_scene_instance_destroy(instance);
    sulfur_graphics_target_destroy(target);
    if (context != NULL) {
        const sulfur_status cleanup = sulfur_graphics_context_destroy(context);
        if (status == SULFUR_STATUS_SUCCESS) status = cleanup;
    }
    return status;
}

static sulfur_status indexed_x3d(void)
{
    enum { SIDE = 256 };
    char *xml = NULL;
    size_t size = 0;
    FILE *stream = open_memstream(&xml, &size);
    if (stream == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    fputs("<X3D profile='Immersive' version='4.0'><Scene><Shape DEF='Shared'>"
        "<IndexedFaceSet DEF='Grid' creaseAngle='.8' coordIndex='", stream);
    for (unsigned y = 0; y + 1 < SIDE; ++y) {
        for (unsigned x = 0; x + 1 < SIDE; ++x) {
            const unsigned corner = y * SIDE + x;
            fprintf(stream, "%u %u %u %u -1 ", corner, corner + 1, corner + SIDE + 1, corner + SIDE);
        }
    }
    fputs("'><Coordinate point='", stream);
    for (unsigned y = 0; y < SIDE; ++y) {
        for (unsigned x = 0; x < SIDE; ++x) {
            fprintf(stream, "%u %u 0 ", x, y);
        }
    }
    fputs("'/><Color color='", stream);
    for (unsigned y = 0; y < SIDE; ++y) {
        for (unsigned x = 0; x < SIDE; ++x) {
            fputs((x + y) % 2 == 0 ? "1 0 0 " : "0 1 0 ", stream);
        }
    }
    fputs("'/></IndexedFaceSet></Shape><Transform translation='260 0 0'><Shape USE='Shared'/></Transform></Scene></X3D>", stream);
    const bool failed = ferror(stream);
    if (fclose(stream) != 0 || failed) {
        free(xml);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_x3d_document *document = NULL;
    sulfur_x3d_document_diagnostic diagnostic;
    sulfur_x3d *model = NULL;
    const double start = now();
    sulfur_status status = sulfur_x3d_document_load_memory(xml, size, NULL, NULL, &diagnostic, &document);
    const double parsed = now();
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_x3d_document_convert(document, &diagnostic, &model);
    }
    const double converted = now();
    free(xml);
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_x3d_node *grid = sulfur_x3d_find_def(document, "Grid");
        const sulfur_mesh *mesh = sulfur_x3d_get_explicit_mesh(model, grid->id);
        const sulfur_mesh_asset *asset = sulfur_mesh_view(mesh);
        sulfur_mesh_memory memory;
        status = sulfur_mesh_get_memory(mesh, &memory);
        if (status == SULFUR_STATUS_SUCCESS) {
            printf("X3D grid %u quads, %u retained vertices, %u indices, %zu XML bytes\n",
                (SIDE-1)*(SIDE-1), asset->vertex_count, asset->index_count, size);
            printf("XML %.2f ms, Scene conversion %.2f ms, retained %zu B, peak builder scratch %zu B\n",
                (parsed - start) * 1000, (converted - parsed) * 1000, memory.retained_bytes, memory.peak_temporary_bytes);
            status = indexed_mesh_phases(asset);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = indexed_mesh_upload(model);
        }
    } else {
        fprintf(stderr, "%s.%s: %s\n", diagnostic.node, diagnostic.field, diagnostic.reason);
    }
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
    return status;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--indexed-x3d") == 0) {
        const sulfur_status status = indexed_x3d();
        if (status != SULFUR_STATUS_SUCCESS) fprintf(stderr, "%s\n", sulfur_status_string(status));
        return status == SULFUR_STATUS_SUCCESS ? EXIT_SUCCESS : EXIT_FAILURE;
    }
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
