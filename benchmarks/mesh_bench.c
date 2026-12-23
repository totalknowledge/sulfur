#define _POSIX_C_SOURCE 200809L
#include <sulfur/animation.h>
#include <sulfur/format/mesh.h>
#include <sulfur/format/x3d_static_scene.h>
#include <sulfur/graphics_scene.h>
#include <sulfur/math/arithmetic.h>
#include <sulfur/math/transform.h>

#include <math.h>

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

static sulfur_status indexed_x3d(bool elevation)
{
    const unsigned columns = 256, rows = elevation ? 160 : 256;
    char *xml = NULL;
    size_t size = 0;
    FILE *stream = open_memstream(&xml, &size);
    if (stream == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    fputs("<X3D profile='Immersive' version='4.0'><Scene><Shape DEF='Shared'>", stream);
    if (elevation) {
        fprintf(stream, "<ElevationGrid DEF='Grid' creaseAngle='.8' xDimension='%u' zDimension='%u' "
            "xSpacing='1.25' zSpacing='2' height='", columns, rows);
        for (unsigned y = 0; y < rows; ++y) {
            for (unsigned x = 0; x < columns; ++x) {
                fprintf(stream, "%d ", (int)((x % 17) * (y % 11)) / 8 - 8);
            }
        }
        fputs("'>", stream);
    } else {
        fputs("<IndexedFaceSet DEF='Grid' creaseAngle='.8' coordIndex='", stream);
        for (unsigned y = 0; y + 1 < rows; ++y) {
            for (unsigned x = 0; x + 1 < columns; ++x) {
                const unsigned corner = y * columns + x;
                fprintf(stream, "%u %u %u %u -1 ", corner, corner + 1, corner + columns + 1, corner + columns);
            }
        }
        fputs("'><Coordinate point='", stream);
        for (unsigned y = 0; y < rows; ++y) {
            for (unsigned x = 0; x < columns; ++x) {
                fprintf(stream, "%u %u 0 ", x, y);
            }
        }
        fputs("'/>", stream);
    }
    fputs("<Color color='", stream);
    for (unsigned y = 0; y < rows; ++y) {
        for (unsigned x = 0; x < columns; ++x) {
            fputs((x + y) % 2 == 0 ? "1 0 0 " : "0 1 0 ", stream);
        }
    }
    fputs(elevation ? "'/></ElevationGrid>" : "'/></IndexedFaceSet>", stream);
    fprintf(stream, "</Shape><Transform translation='%u 0 0'><Shape USE='Shared'/></Transform></Scene></X3D>",
        elevation ? 330U : 260U);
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
                (columns - 1) * (rows - 1), asset->vertex_count, asset->index_count, size);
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

static sulfur_status extrusion_benchmark(void)
{
    enum { PROFILE_POINTS = 128, SPINE_POINTS = 192 };
    sulfur_vec2d profile[PROFILE_POINTS];
    sulfur_vec3d spine[SPINE_POINTS];
    for (unsigned i = 0; i < PROFILE_POINTS; ++i) {
        const double angle = 2 * SULFUR_MATH_PI_F64 * i / PROFILE_POINTS;
        profile[i] = (sulfur_vec2d){cos(angle), -.65 * sin(angle)};
    }
    for (unsigned i = 0; i < SPINE_POINTS; ++i) {
        spine[i] = (sulfur_vec3d){1.8 * sin(.025 * i), .19 * i, .8 * sin(.031 * i)};
    }
    sulfur_extrusion_profile stats;
    const sulfur_primitive_extrusion_description desc = {.cross_section = profile, .spine = spine,
        .cross_section_count = PROFILE_POINTS, .spine_count = SPINE_POINTS, .closed_profile = true,
        .begin_cap = true, .end_cap = true, .crease_radians = .8, .retain_sources = true, .profile = &stats};
    sulfur_primitive_mesh *primitive;
    sulfur_status status = sulfur_primitive_extrusion(&desc, NULL, &primitive);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    printf("Native extrusion, %u profile samples, %u spine points, %u vertices, %u triangles\n",
        PROFILE_POINTS, SPINE_POINTS, primitive->geometry.vertex_count, primitive->geometry.index_count / 3);
    printf("Frames %.3f ms, vertex generation %.3f ms, triangulation %.3f ms, normals %.3f ms\n",
        stats.frame_seconds * 1000, stats.vertex_seconds * 1000, stats.triangulation_seconds * 1000,
        stats.normal_seconds * 1000);
    printf("Conservative working allocation bound %zu B, retained mesh %zu B\n",
        stats.working_bytes_bound, stats.retained_bytes);
    sulfur_primitive_mesh_destroy(primitive);

    char *xml = NULL;
    size_t size = 0;
    FILE *stream = open_memstream(&xml, &size);
    if (stream == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    fputs("<X3D profile='Immersive' version='4.0'><Scene><Shape DEF='Shared'>"
        "<Extrusion creaseAngle='.8' crossSection='", stream);
    for (unsigned i = 0; i <= PROFILE_POINTS; ++i) {
        const sulfur_vec2d point = profile[i % PROFILE_POINTS];
        fprintf(stream, "%.9g %.9g ", point.x, point.y);
    }
    fputs("' spine='", stream);
    for (unsigned i = 0; i < SPINE_POINTS; ++i) {
        fprintf(stream, "%.9g %.9g %.9g ", spine[i].x, spine[i].y, spine[i].z);
    }
    fputs("'/></Shape><Transform translation='5 0 0'><Shape USE='Shared'/></Transform></Scene></X3D>", stream);
    const bool failed = ferror(stream);
    if (fclose(stream) != 0 || failed) {
        free(xml);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_x3d_document *document = NULL;
    sulfur_x3d_document_diagnostic diagnostic;
    sulfur_x3d *model = NULL;
    const double start = now();
    status = sulfur_x3d_document_load_memory(xml, size, NULL, NULL, &diagnostic, &document);
    const double parsed = now();
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_x3d_document_convert(document, &diagnostic, &model);
    }
    free(xml);
    if (status == SULFUR_STATUS_SUCCESS) {
        printf("XML %.3f ms, Scene conversion %.3f ms\n", (parsed - start) * 1000, (now() - parsed) * 1000);
        status = indexed_mesh_upload(model);
    } else {
        fprintf(stderr, "%s.%s: %s\n", diagnostic.node, diagnostic.field, diagnostic.reason);
    }
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
    return status;
}

static void report_nurbs_mesh(const char *label, const sulfur_primitive_mesh *mesh, double start)
{
    const sulfur_geometry_view *geometry = &mesh->geometry;
    const size_t retained = sizeof(*mesh) + mesh->section_count * sizeof(*mesh->sections) +
        (size_t)geometry->vertex_count * (2 * sizeof(sulfur_vec3f) + sizeof(sulfur_vec2f)) +
        (size_t)geometry->index_count * sizeof(uint32_t);
    printf("%s %.3f ms, %u vertices, %u triangles, %zu B retained geometry\n", label, (now()-start)*1000,
        geometry->vertex_count, geometry->index_count/3, retained);
}

static sulfur_status nurbs_benchmark(void)
{
    enum { COUNT = 32768 };
    const double quadratic[] = {0,0,0,1,1,1};
    const sulfur_nurbs_axis axis = {quadratic,3,3,6};
    const sulfur_vec3d points[] = {{0,0,0},{2,0,1},{4,0,0},{0,1,1},{2,1,3},{4,1,0},{0,2,0},{2,2,1},{4,2,0}};
    const sulfur_vec3d adjacent[] = {{4,0,0},{6,0,0},{8,0,0},{4,1,0},{6,1,1},{8,1,0},{4,2,0},{6,2,0},{8,2,0}};
    const sulfur_nurbs_curve curve = {.axis = axis, .control_points = points};
    const sulfur_nurbs_surface surface = {.u = axis, .v = axis, .control_points = points};
    const sulfur_nurbs_surface neighbor = {.u = axis, .v = axis, .control_points = adjacent};
    double *u = calloc(COUNT,sizeof(*u));
    sulfur_vec2d *uv = calloc(COUNT,sizeof(*uv));
    sulfur_nurbs_curve_result *curve_values = calloc(COUNT,sizeof(*curve_values));
    sulfur_nurbs_surface_result *surface_values = calloc(COUNT,sizeof(*surface_values));
    sulfur_status status = SULFUR_STATUS_ALLOCATION_FAILED;
    if (u != NULL && uv != NULL && curve_values != NULL && surface_values != NULL) {
        for (uint32_t i = 0; i < COUNT; ++i) {
            u[i] = (double)i / (COUNT - 1);
            uv[i] = (sulfur_vec2d){u[i],(double)((1237U*i)%COUNT)/(COUNT-1)};
        }
        const double start = now();
        status = sulfur_nurbs_curve_evaluate_many_f64(&curve,u,COUNT,NULL,curve_values);
        const double curves = now() - start;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_nurbs_surface_evaluate_many_f64(&surface,uv,COUNT,NULL,surface_values);
            const double surfaces = now() - start - curves;
            if (status == SULFUR_STATUS_SUCCESS) {
                printf("Curve position and derivative %.3f ms (%.0f samples/s)\n",curves*1000,COUNT/curves);
                printf("Surface position, derivatives and normal %.3f ms (%.0f samples/s)\n",surfaces*1000,COUNT/surfaces);
                printf("Batch caller storage %zu B\n", (size_t)COUNT*(sizeof(*u)+sizeof(*uv)+sizeof(*curve_values)+sizeof(*surface_values)));
            }
        }
    }
    free(surface_values);
    free(curve_values);
    free(uv);
    free(u);
    if (status != SULFUR_STATUS_SUCCESS) return status;

    const sulfur_nurbs_tessellation settings = {.u_subdivisions = 128, .v_subdivisions = 96};
    sulfur_primitive_mesh *mesh = NULL, *second = NULL;
    double start = now();
    status = sulfur_nurbs_surface_tessellate(&surface,&settings,&mesh);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    report_nurbs_mesh("Surface tessellation",mesh,start);
    sulfur_primitive_mesh_destroy(mesh);

    sulfur_vec2d outer[] = {{0,0},{1,0},{1,1},{0,1}}, hole[] = {{.25,.25},{.25,.75},{.75,.75},{.75,.25}};
    const sulfur_contour_f64 loops[] = {{outer,4,true},{hole,4,true}};
    start = now();
    status = sulfur_nurbs_trimmed_surface_tessellate(&surface,&settings,loops,2,&mesh);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    report_nurbs_mesh("Trimmed surface tessellation",mesh,start);
    sulfur_primitive_mesh_destroy(mesh);
    start = now();
    if (!sulfur_nurbs_boundaries_match(&surface,SULFUR_NURBS_MAX_U,&neighbor,SULFUR_NURBS_MIN_U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    status = sulfur_nurbs_surface_tessellate(&surface,&settings,&mesh);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_nurbs_surface_tessellate(&neighbor,&settings,&second);
    if (status == SULFUR_STATUS_SUCCESS) {
        printf("Matched and tessellated two patches in %.3f ms, %u triangles\n",
            (now()-start)*1000,(mesh->geometry.index_count+second->geometry.index_count)/3);
        for (uint32_t j = 0; j <= settings.v_subdivisions; ++j) {
            const uint32_t stride = settings.u_subdivisions + 1;
            const sulfur_vec3f a = mesh->positions[j*stride+settings.u_subdivisions], b = second->positions[j*stride];
            if (a.x != b.x || a.y != b.y || a.z != b.z) status = SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    sulfur_primitive_mesh_destroy(second);
    sulfur_primitive_mesh_destroy(mesh);
    if (status != SULFUR_STATUS_SUCCESS) return status;

    const char xml[] = "<X3D profile='Full' version='4.0'><Scene>"
        "<Shape DEF='Patch'><NurbsPatchSurface uDimension='3' vDimension='3' uTessellation='128' vTessellation='96'>"
        "<Coordinate point='0 0 0, 2 0 1, 4 0 0, 0 1 1, 2 1 3, 4 1 0, 0 2 0, 2 2 1, 4 2 0'/>"
        "</NurbsPatchSurface></Shape><Transform translation='5 0 0'><Shape USE='Patch'/></Transform></Scene></X3D>";
    sulfur_x3d_document *document = NULL;
    sulfur_x3d *model = NULL;
    status = sulfur_x3d_document_load_memory(xml,sizeof(xml)-1,NULL,NULL,NULL,&document);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_x3d_document_convert(document,NULL,&model);
    if (status == SULFUR_STATUS_SUCCESS) status = indexed_mesh_upload(model);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
    return status;
}

static sulfur_status camera_benchmark(void)
{
    const char xml[] = "<X3D profile='Full' version='4.0'><Scene><Viewpoint position='0 2 8'/>"
        "<Background skyAngle='1.5' skyColor='.05 .1 .3 .6 .7 .8'/><Fog visibilityRange='20'/>"
        "<LOD range='12'><Shape><Box/></Shape><Shape><Sphere/></Shape></LOD>"
        "<Billboard><Transform translation='2 0 0'><Shape><Box/></Shape></Transform></Billboard></Scene></X3D>";
    sulfur_x3d_document *document = NULL;
    sulfur_x3d *model = NULL;
    sulfur_scene_instance *instance = NULL;
    sulfur_graphics_context *context = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_graphics_scene_renderer *renderer = NULL;
    sulfur_status status = sulfur_x3d_document_load_memory(xml,sizeof(xml)-1,NULL,NULL,NULL,&document);
#define CAMERA_STEP(...) if (status == SULFUR_STATUS_SUCCESS) status = (__VA_ARGS__)
    CAMERA_STEP(sulfur_x3d_document_convert(document,NULL,&model));
    CAMERA_STEP(sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance));
    CAMERA_STEP(sulfur_x3d_select_viewpoint(model,instance,0));
    uint32_t occurrence;
    CAMERA_STEP(sulfur_x3d_get_viewpoint(model,0,&occurrence));
    sulfur_scene_camera_pose pose;
    CAMERA_STEP(sulfur_scene_instance_camera_pose(instance,occurrence,1,&pose));
    const sulfur_scene_navigation navigation = sulfur_scene_navigation_default();
    enum { ITERATIONS = 5000, FRAMES = 80 };
    double start = now();
    for (unsigned i = 0; i < ITERATIONS && status == SULFUR_STATUS_SUCCESS; ++i) {
        CAMERA_STEP(sulfur_scene_camera_navigate(instance,&pose,&navigation,SULFUR_SCENE_NAV_EXAMINE,
            (sulfur_scene_navigation_motion){.yaw = .0001}));
    }
    const double navigation_us = (now()-start)*1e6/ITERATIONS;
    const sulfur_rayd ray = {{0,0,6},{0,0,-1}};
    start = now();
    for (unsigned i = 0; i < ITERATIONS && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_scene_ray_hit hit;
        CAMERA_STEP(sulfur_scene_instance_ray_cast(instance,ray,20,true,&hit));
    }
    const double collision_us = (now()-start)*1e6/ITERATIONS;
    start = now();
    for (unsigned i = 0; i < ITERATIONS && status == SULFUR_STATUS_SUCCESS; ++i) {
        CAMERA_STEP(sulfur_scene_instance_set_camera_pose(instance,occurrence,1,&pose));
        CAMERA_STEP(sulfur_x3d_update_view(model,instance,0,1));
    }
    const double camera_us = (now()-start)*1e6/ITERATIONS;
    CAMERA_STEP(sulfur_graphics_context_create(&context));
    CAMERA_STEP(sulfur_graphics_offscreen_target_create(context,192,192,&target));
    CAMERA_STEP(sulfur_graphics_scene_renderer_create(context,instance,&renderer));
    start = now();
    CAMERA_STEP(sulfur_graphics_scene_renderer_prepare(renderer,SULFUR_DEFORMATION_AUTO));
    const double prepare_ms = (now()-start)*1e3;
    sulfur_graphics_scene_draw draw = {.draw_background=true,.depth={.test=true,.write=true}};
    CAMERA_STEP(sulfur_graphics_scene_camera_prepare(instance,occurrence,1,&draw.camera));
    CAMERA_STEP(sulfur_graphics_begin(target,192,192,1));
    start = now();
    CAMERA_STEP(sulfur_graphics_scene_renderer_draw(renderer,target,&draw));
    const double background_first_ms = (now()-start)*1e3;
    CAMERA_STEP(sulfur_graphics_end(target));
    CAMERA_STEP(sulfur_graphics_target_wait(target));
    sulfur_graphics_scene_stats stats = {0};
    CAMERA_STEP(sulfur_graphics_scene_renderer_get_stats(renderer,&stats));
    const unsigned long long uploads = stats.mesh_uploads;
    double frames_ms[2] = {0};
    for (unsigned pass = 0; pass < 2 && status == SULFUR_STATUS_SUCCESS; ++pass) {
        if (pass == 1) {
            const sulfur_scene_binding fog = sulfur_scene_instance_binding(instance,SULFUR_SCENE_BIND_FOG);
            CAMERA_STEP(sulfur_scene_instance_bind(instance,SULFUR_SCENE_BIND_FOG,fog.occurrence,false,1));
        }
        start = now();
        for (unsigned i = 0; i < FRAMES && status == SULFUR_STATUS_SUCCESS; ++i) {
            CAMERA_STEP(sulfur_scene_camera_navigate(instance,&pose,&navigation,SULFUR_SCENE_NAV_EXAMINE,
                (sulfur_scene_navigation_motion){.yaw = .0001}));
            CAMERA_STEP(sulfur_scene_instance_set_camera_pose(instance,occurrence,1,&pose));
            CAMERA_STEP(sulfur_x3d_update_view(model,instance,0,1));
            CAMERA_STEP(sulfur_graphics_scene_renderer_prepare(renderer,SULFUR_DEFORMATION_AUTO));
            CAMERA_STEP(sulfur_graphics_scene_camera_prepare(instance,occurrence,1,&draw.camera));
            CAMERA_STEP(sulfur_graphics_begin(target,192,192,1));
            CAMERA_STEP(sulfur_graphics_scene_renderer_draw(renderer,target,&draw));
            CAMERA_STEP(sulfur_graphics_end(target));
            CAMERA_STEP(sulfur_graphics_target_wait(target));
        }
        frames_ms[pass] = 1e3*(now()-start)/FRAMES;
    }
    CAMERA_STEP(sulfur_graphics_scene_renderer_get_stats(renderer,&stats));
    if (status == SULFUR_STATUS_SUCCESS) {
        printf("Camera %.2f us, navigation %.2f us, collision %.2f us, renderer prepare %.2f ms\n",
            camera_us,navigation_us,collision_us,prepare_ms);
        printf("First background draw %.2f ms, environment %llu B, mesh uploads %llu -> %llu\n",
            background_first_ms,(unsigned long long)stats.environment_device_bytes,uploads,(unsigned long long)stats.mesh_uploads);
        printf("Frame with fog %.2f ms, without fog %.2f ms\n",frames_ms[0],frames_ms[1]);
        if (stats.mesh_uploads != uploads) status = SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (target != NULL) sulfur_graphics_target_destroy(target);
    if (renderer != NULL) {
        const sulfur_status cleanup = sulfur_graphics_scene_renderer_destroy(renderer);
        if (status == SULFUR_STATUS_SUCCESS) status = cleanup;
    }
    if (context != NULL) {
        const sulfur_status cleanup = sulfur_graphics_context_destroy(context);
        if (status == SULFUR_STATUS_SUCCESS) status = cleanup;
    }
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
#undef CAMERA_STEP
    return status;
}

static sulfur_status interpolation_benchmark(void)
{
    enum { KEY_COUNT = 4, COMPONENTS = 3, SAMPLES = 100 };
    const uint32_t sizes[] = {1024,32768,262144};
    const double keys[] = {-2,0,1,4};
    for (unsigned i = 0; i < sizeof(sizes)/sizeof(sizes[0]); ++i) {
        const size_t elements = (size_t)sizes[i]*COMPONENTS;
        double *frames = malloc(KEY_COUNT*elements*sizeof(*frames));
        float *output = malloc(elements*sizeof(*output));
        if (frames == NULL || output == NULL) {
            free(frames);
            free(output);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        for (unsigned key = 0; key < KEY_COUNT; ++key) {
            for (size_t x = 0; x < elements; ++x) {
                frames[key*elements+x] = (double)x + 8*keys[key];
            }
        }
        const sulfur_animation_interpolator_description description = {.mode = SULFUR_ANIMATION_INTERPOLATE_LINEAR,
            .keys = keys, .key_count = KEY_COUNT, .components = COMPONENTS, .values = frames, .value_count = KEY_COUNT*sizes[i]};
        sulfur_animation_interpolator *sampler = NULL;
        const double setup_start = now();
        sulfur_status status = sulfur_animation_interpolator_create(&description, &sampler);
        const double setup = now()-setup_start;
        free(frames);
        const double sampling_start = now();
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_animation_interpolator_sample(sampler, .375, output, elements);
        }
        for (unsigned sample = 1; sample < SAMPLES && status == SULFUR_STATUS_SUCCESS; ++sample) {
            status = sulfur_animation_interpolator_sample(sampler, .375, output, elements);
        }
        const double sampling = now()-sampling_start;
        for (size_t x = 0; x < elements && status == SULFUR_STATUS_SUCCESS; ++x) {
            if (output[x] != (float)(x+3)) {
                status = SULFUR_STATUS_COMPUTE_FAILED;
            }
        }
        printf("%u coordinates, %u keys, %u samples, %.3f ms setup, %.3f ms/sample, %zu output bytes\n",
            sizes[i],KEY_COUNT,SAMPLES,1000*setup,1000*sampling/SAMPLES,elements*sizeof(*output));
        free(output);
        sulfur_animation_interpolator_destroy(sampler);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status cascade_benchmark(void)
{
    enum { CHAIN = 256, FRAMES = 200 };
    char *xml = malloc(256*1024);
    if (xml == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    size_t used = (size_t)snprintf(xml,256*1024,"<X3D profile='Immersive' version='4.0'><Scene>"
        "<TimeSensor DEF='Clock' loop='true' cycleInterval='2'/><Transform DEF='End'/>"
        "<ROUTE fromNode='Clock' fromField='fraction_changed' toNode='I0' toField='set_fraction'/>");
    for (unsigned i = 0; i < CHAIN; ++i) {
        used += (size_t)snprintf(xml+used,256*1024-used,
            "<ScalarInterpolator DEF='I%u' key='0 1' keyValue='0 1'/>",i);
        if (i != 0) {
            used += (size_t)snprintf(xml+used,256*1024-used,
                "<ROUTE fromNode='I%u' fromField='value_changed' toNode='I%u' toField='set_fraction'/>",i-1,i);
        }
    }
    used += (size_t)snprintf(xml+used,256*1024-used,"</Scene></X3D>");
    sulfur_x3d_document *document = NULL;
    sulfur_x3d *model = NULL;
    sulfur_scene_instance *instance = NULL;
    sulfur_x3d_runtime *runtime = NULL;
    sulfur_status status = sulfur_x3d_document_load_memory(xml,used,NULL,NULL,NULL,&document);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_x3d_document_convert(document,NULL,&model);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_create(sulfur_x3d_get_scene(model),&instance);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_x3d_runtime_create(model,instance,&runtime);
    sulfur_x3d_runtime_trace(runtime,true);
    const double start = now();
    for (unsigned i = 0; i < FRAMES && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_x3d_runtime_step(runtime,i/100.0,1);
    }
    const double seconds = now()-start;
    const sulfur_x3d_route_trace *trace = sulfur_x3d_runtime_get_trace(runtime,CHAIN-1);
    if (status == SULFUR_STATUS_SUCCESS && (trace == NULL || trace->deliveries != FRAMES ||
        fabs(trace->value[0]-(FRAMES-1)/200.0) > 1e-6)) {
        status = SULFUR_STATUS_COMPUTE_FAILED;
    }
    printf("%u routes, %u timestamps, %.3f ms total, %.3f us/delivery\n",
        CHAIN,FRAMES,1000*seconds,1e6*seconds/(CHAIN*FRAMES));
    sulfur_x3d_runtime_destroy(runtime);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(model);
    sulfur_x3d_document_destroy(document);
    free(xml);
    return status;
}

static sulfur_status picking_benchmark(void)
{
    enum { COLUMNS = 100, ROWS = 60, QUERIES = 400 };
    const sulfur_vec3f positions[] = {{-.4f,-.4f,0},{.4f,-.4f,0},{0,.4f,0}};
    const uint32_t indices[] = {0,1,2};
    const sulfur_mesh_section section = {.material = UINT32_MAX,.index_count = 3,.topology = SULFUR_MESH_TRIANGLES};
    const sulfur_scene_mesh mesh = {.geometry = {.positions = positions,.indices = indices,.sections = &section,
        .vertex_count = 3,.index_count = 3,.section_count = 1,.bounds.box = {{-.4f,-.4f,0},{.4f,.4f,0}}}};
    sulfur_scene *scene = NULL;
    sulfur_scene_instance *instance = NULL;
    uint32_t mesh_index, definition;
    sulfur_status status = sulfur_scene_create(NULL,&scene);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_add_mesh(scene,&mesh,&mesh_index);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_scene_node shape = sulfur_scene_node_default();
        shape.mesh = mesh_index;
        status = sulfur_scene_add_definition(scene,&shape,&definition);
    }
    uint32_t first = UINT32_MAX;
    for (unsigned i = 0; i < COLUMNS*ROWS && status == SULFUR_STATUS_SUCCESS; ++i) {
        uint32_t occurrence;
        status = sulfur_scene_instantiate(scene,definition,UINT32_MAX,&occurrence);
        if (i == 0 && status == SULFUR_STATUS_SUCCESS) first = occurrence;
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_create(sulfur_scene_get_asset(scene),&instance);
    for (unsigned i = 0; i < COLUMNS*ROWS && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_mat4f local = sulfur_transform_translation_f32((sulfur_vec3f){i%COLUMNS,i/COLUMNS,0});
        status = sulfur_scene_instance_set_local(instance,first+i,local);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_update(instance);
    const double start = now();
    for (unsigned i = 0; i < QUERIES && status == SULFUR_STATUS_SUCCESS; ++i) {
        const uint32_t index = (i*53)%(COLUMNS*ROWS);
        const sulfur_rayd ray = {{index%COLUMNS,index/COLUMNS,1},{0,0,-1}};
        sulfur_scene_pick_hit hit;
        size_t count;
        status = sulfur_scene_instance_pick(instance,ray,2,NULL,NULL,&hit,1,&count);
        if (status == SULFUR_STATUS_SUCCESS && (count != 1 || hit.occurrence != first+index || hit.distance != 1)) {
            status = SULFUR_STATUS_COMPUTE_FAILED;
        }
    }
    const double elapsed = now()-start;
    printf("%d occurrences, %d nearest-hit queries, %.3f ms total, %.3f us/query\n",
        COLUMNS*ROWS,QUERIES,1000*elapsed,1e6*elapsed/QUERIES);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);
    return status;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--scene-pick") == 0) {
        const sulfur_status status = picking_benchmark();
        if (status != SULFUR_STATUS_SUCCESS) fprintf(stderr,"%s\n",sulfur_status_string(status));
        return status == SULFUR_STATUS_SUCCESS ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc == 2 && strcmp(argv[1], "--event-cascade") == 0) {
        const sulfur_status status = cascade_benchmark();
        if (status != SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "%s\n", sulfur_status_string(status));
        }
        return status == SULFUR_STATUS_SUCCESS ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc == 2 && strcmp(argv[1], "--interpolation") == 0) {
        const sulfur_status status = interpolation_benchmark();
        if (status != SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "%s\n", sulfur_status_string(status));
        }
        return status == SULFUR_STATUS_SUCCESS ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc == 2 && strcmp(argv[1], "--camera-x3d") == 0) {
        const sulfur_status status = camera_benchmark();
        if (status != SULFUR_STATUS_SUCCESS) fprintf(stderr,"%s\n",sulfur_status_string(status));
        return status == SULFUR_STATUS_SUCCESS ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc == 2 && strcmp(argv[1], "--nurbs-x3d") == 0) {
        const sulfur_status status = nurbs_benchmark();
        if (status != SULFUR_STATUS_SUCCESS) fprintf(stderr, "%s\n", sulfur_status_string(status));
        return status == SULFUR_STATUS_SUCCESS ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc == 2 && strcmp(argv[1], "--extrusion-x3d") == 0) {
        const sulfur_status status = extrusion_benchmark();
        if (status != SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "%s\n", sulfur_status_string(status));
        }
        return status == SULFUR_STATUS_SUCCESS ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (argc == 2 && (strcmp(argv[1], "--indexed-x3d") == 0 || strcmp(argv[1], "--elevation-x3d") == 0)) {
        const sulfur_status status = indexed_x3d(strcmp(argv[1], "--elevation-x3d") == 0);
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
