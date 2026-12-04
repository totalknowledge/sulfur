#include <sulfur/mesh.h>

#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <cmocka.h>
#include <stdlib.h>
#include <string.h>

static const sulfur_vec3f positions[] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {-0.f, 0, 0}};
static const uint32_t triangles[] = {0, 1, 2, 4, 3, 1};

static sulfur_mesh_attribute stream(const void *data, size_t size, uint32_t count, sulfur_mesh_attribute_rate rate)
{
    return (sulfur_mesh_attribute){.data = data, .byte_count = size, .count = count, .rate = rate};
}

static sulfur_mesh_batch faces(void)
{
    return (sulfur_mesh_batch){.positions = stream(positions, sizeof(positions), 5, SULFUR_MESH_ATTRIBUTE_VERTEX),
                               .vertices = triangles,
                               .corner_count = 6,
                               .material = UINT32_MAX};
}

struct polygon_reports {
    unsigned omitted, recovered;
    sulfur_polygon_failure reason;
};

static void record_polygon(uint32_t face, const sulfur_polygon_result *result, bool omitted, void *user)
{
    struct polygon_reports *reports = user;
    if (omitted) {
        assert_int_equal(face,20);
        ++reports->omitted;
    }
    if (result->removed_closing_vertex) {
        ++reports->recovered;
    }
    if (result->failure != SULFUR_POLYGON_VALID) {
        reports->reason = result->failure;
    }
}

static void test_polygon_recovery_mappings(void **state)
{
    (void)state;
    const sulfur_vec3f points[] = {{0,0,0},{1,0,0},{1,1,0},{0,1,0},{2,2,0},{3,2,0},{3,3,.15f},{2,3,0}};
    const uint32_t runs[] = {4,5}, faces[] = {20,30}, groups[] = {3,4};
    const uint32_t corners[] = {0,2,3,1,4,5,6,7,4};
    const sulfur_vec2f uv[] = {{0,0},{1,0},{1,1},{0,1},{.25f,.1f},{.75f,.1f},{.75f,.9f},{.25f,.9f}};
    const sulfur_vec4f colors[] = {{1,0,0,1},{0,1,0,1}};
    const sulfur_vec3f normals[] = {{0,0,1},{0,1,0}};
    const uint32_t normal_map[] = {0,1,0,1,0,1,0,1,0};
    const uint32_t uv_map[] = {0,2,3,1,7,6,5,4,7};
    const sulfur_mesh_input_attribute_set extra[] = {
        {.kind = SULFUR_MESH_TEXCOORD,.set = 1,.attribute = {.data = uv,.count = 8,.byte_count = sizeof(uv),
            .rate = SULFUR_MESH_ATTRIBUTE_CORNER,.indices = uv_map,.index_count = 9}},
        {.kind = SULFUR_MESH_COLOR,.set = 1,.attribute = {.data = colors,.count = 2,
            .byte_count = sizeof(colors),.rate = SULFUR_MESH_ATTRIBUTE_FACE}},
    };
    const sulfur_mesh_batch batch = {.positions = stream(points,sizeof(points),8,SULFUR_MESH_ATTRIBUTE_VERTEX),
        .texcoords = stream(uv,sizeof(uv),8,SULFUR_MESH_ATTRIBUTE_VERTEX),
        .colors = stream(colors,sizeof(colors),2,SULFUR_MESH_ATTRIBUTE_FACE),
        .normals = {.data = normals,.count = 2,.byte_count = sizeof(normals),.rate = SULFUR_MESH_ATTRIBUTE_CORNER,
            .indices = normal_map,.index_count = 9},
        .vertices = corners,.corner_count = 9,.polygon_sizes = runs,.polygon_count = 2,.face_ids = faces,
        .face_count = 2,.smoothing_groups = groups,.topology = SULFUR_MESH_INPUT_POLYGONS,
        .material = 0,.section_identity = 19,.attribute_sets = extra,.attribute_set_count = 2};
    const sulfur_mesh_material material = sulfur_mesh_material_default(SULFUR_SHADING_TRADITIONAL);
    struct polygon_reports reports = {0};
    sulfur_mesh_build_options options = {.limits = {.max_indices = 6},.polygon_policy = SULFUR_POLYGON_NONPLANAR,
        .skip_invalid_polygon_faces = true,.recover_polygon_closure = true,.retain_attribute_origins = true,
        .report_polygon = record_polygon,.polygon_user = &reports};
    sulfur_mesh *mesh = NULL;
    assert_int_equal(sulfur_mesh_build(&batch,&options,&material,1,NULL,0,&mesh),SULFUR_STATUS_SUCCESS);
    assert_int_equal(reports.omitted,1);
    assert_int_equal(reports.recovered,1);
    assert_int_equal(reports.reason,SULFUR_POLYGON_INTERSECTING_BOUNDARY);
    const sulfur_mesh_asset *asset = sulfur_mesh_view(mesh);
    assert_int_equal(asset->index_count,6);
    assert_int_equal(asset->sections[0].index_count,6);
    assert_int_equal(asset->sections[0].material,0);
    sulfur_mesh_mappings mappings;
    assert_int_equal(sulfur_mesh_get_mappings(mesh,&mappings),SULFUR_STATUS_SUCCESS);
    assert_int_equal(mappings.section_identities[0],19);
    sulfur_mesh_attribute_set secondary_uv, secondary_color;
    assert_int_equal(sulfur_mesh_asset_get_attribute_set(asset,SULFUR_MESH_TEXCOORD,1,&secondary_uv),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_mesh_asset_get_attribute_set(asset,SULFUR_MESH_COLOR,1,&secondary_color),SULFUR_STATUS_SUCCESS);
    for (uint32_t i = 0; i < 6; ++i) {
        const uint32_t corner = mappings.corners[i].corner;
        const uint32_t rendered = asset->indices[i];
        assert_true(corner >= 4 && corner < 8);
        assert_int_equal(mappings.corners[i].face,30);
        assert_int_equal(mappings.attribute_origins[rendered].position,corners[corner]);
        assert_int_equal(mappings.attribute_origins[rendered].normal,normal_map[corner]);
        assert_float_equal(asset->colors[rendered].y,1,1e-6);
        assert_float_equal(((const sulfur_vec4f *)secondary_color.data)[rendered].y,1,1e-6);
        assert_float_equal(((const sulfur_vec2f *)secondary_uv.data)[rendered].x,uv[uv_map[corner]].x,1e-6);
    }
    sulfur_mesh_destroy(mesh);
    options.skip_invalid_polygon_faces = false;
    assert_int_equal(sulfur_mesh_build(&batch,&options,&material,1,NULL,0,&mesh),SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(mesh);
    options.skip_invalid_polygon_faces = true;
    options.limits.max_polygon_work = 1;
    assert_int_equal(sulfur_mesh_build(&batch,&options,&material,1,NULL,0,&mesh),SULFUR_STATUS_INVALID_RANGE);
    assert_null(mesh);
    assert_int_equal(reports.reason,SULFUR_POLYGON_WORK_LIMIT);
}

static void test_attribute_consolidation(void **state)
{
    (void)state;
    sulfur_mesh_batch batch = faces();
    const sulfur_vec2f uv[] = {{0, 0}, {1, 0}, {0, 1}, {.5f, 0}};
    const uint32_t uv_indices[] = {0, 1, 2, 3, 2, 1};
    batch.texcoords = stream(uv, sizeof(uv), 4, SULFUR_MESH_ATTRIBUTE_CORNER);
    batch.texcoords.indices = uv_indices;
    batch.texcoords.index_count = 6;
    const sulfur_vec4f colors[] = {{1, 1, 1, .2f}, {1, 1, 1, .8f}};
    batch.colors = stream(colors, sizeof(colors), 2, SULFUR_MESH_ATTRIBUTE_FACE);
    const sulfur_vec3f normal = {0, 0, 1};
    batch.normals = stream(&normal, sizeof(normal), 1, SULFUR_MESH_ATTRIBUTE_CONSTANT);
    sulfur_mesh *mesh = NULL;
    assert_int_equal(sulfur_mesh_build(&batch, NULL, NULL, 0, NULL, 0, &mesh), SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_asset *asset = sulfur_mesh_view(mesh);
    assert_int_equal(asset->vertex_count, 6);
    assert_float_equal(asset->texcoords[asset->indices[3]].x, .5f, .0001f);
    assert_float_equal(asset->colors[asset->indices[2]].w, .2f, .0001f);
    assert_float_equal(asset->colors[asset->indices[3]].w, .8f, .0001f);
    sulfur_mesh_destroy(mesh);

    batch.colors = (sulfur_mesh_attribute){0};
    assert_int_equal(sulfur_mesh_build(&batch, NULL, NULL, 0, NULL, 0, &mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_mesh_view(mesh)->vertex_count, 5);
    sulfur_mesh_destroy(mesh);
    batch.texcoords = (sulfur_mesh_attribute){0};
    assert_int_equal(sulfur_mesh_build(&batch, NULL, NULL, 0, NULL, 0, &mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_mesh_view(mesh)->vertex_count, 4);
    sulfur_mesh_mappings mappings;
    assert_int_equal(sulfur_mesh_get_mappings(mesh, &mappings), SULFUR_STATUS_SUCCESS);
    assert_int_equal(mappings.vertices[0].position, 0);
    assert_int_equal(mappings.corners[3].corner, 3);
    assert_int_equal(mappings.corners[3].face, 1);
    sulfur_mesh_destroy(mesh);

    sulfur_mesh_vertex_source sources[] = {
        {0, 7, 4, 2, 0}, {1, 8, 5, 3, 0}, {2, 9, 6, 4, 0}, {3, 10, 7, 5, 0}, {4, 11, 4, 2, 0}};
    batch.position_sources = sources;
    batch.position_source_count = 5;
    assert_int_equal(sulfur_mesh_build(&batch, NULL, NULL, 0, NULL, 0, &mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_mesh_view(mesh)->vertex_count, 5);
    assert_int_equal(sulfur_mesh_get_mappings(mesh, &mappings), SULFUR_STATUS_SUCCESS);
    assert_int_equal(mappings.vertices[3].control_point, 11);
    assert_int_equal(mappings.vertices[3].skin, 4);
    assert_int_equal(mappings.vertices[3].morph, 2);
    sulfur_mesh_destroy(mesh);

    const sulfur_mesh_build_options identity = {.deduplication = SULFUR_MESH_DEDUP_SOURCE};
    batch.position_sources = NULL;
    batch.position_source_count = 0U;
    assert_int_equal(sulfur_mesh_build(&batch, &identity, NULL, 0, NULL, 0, &mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_mesh_view(mesh)->vertex_count, 5);
    sulfur_mesh_destroy(mesh);
}

static void test_normal_generation(void **state)
{
    (void)state;
    sulfur_mesh_batch batch = faces();
    const uint32_t indices[] = {0, 1, 2, 0, 3, 1};
    uint32_t groups[] = {2U, 2U};
    batch.vertices = indices;
    batch.face_count = 2;
    batch.smoothing_groups = groups;
    const sulfur_vec3f explicit_normal = {1, 0, 0};
    const uint32_t explicit_indices[] = {UINT32_MAX, UINT32_MAX, 0, UINT32_MAX, UINT32_MAX, UINT32_MAX};
    batch.normals = stream(&explicit_normal, sizeof(explicit_normal), 1, SULFUR_MESH_ATTRIBUTE_CORNER);
    batch.normals.indices = explicit_indices;
    batch.normals.index_count = 6;
    const sulfur_vec2f uv[] = {{0, 0}, {1, 0}, {0, 1}, {.5f, 0}, {1, 1}, {1, 0}};
    batch.texcoords = stream(uv, sizeof(uv), 6, SULFUR_MESH_ATTRIBUTE_CORNER);
    sulfur_mesh_build_options options = {.normals = SULFUR_MESH_NORMAL_MISSING_SMOOTH, .crease_radians = 2.};
    sulfur_mesh *mesh = NULL;
    assert_int_equal(sulfur_mesh_build(&batch, &options, NULL, 0, NULL, 0, &mesh), SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_asset *asset = sulfur_mesh_view(mesh);
    assert_int_equal(asset->vertex_count, 5);
    assert_float_equal(asset->normals[asset->indices[0]].y, .707107f, .00001f);
    assert_float_equal(asset->normals[asset->indices[3]].z, .707107f, .00001f);
    assert_float_equal(asset->normals[asset->indices[2]].x, 1.f, .00001f);
    sulfur_mesh_destroy(mesh);

    options.crease_radians = .8;
    assert_int_equal(sulfur_mesh_build(&batch, &options, NULL, 0, NULL, 0, &mesh), SULFUR_STATUS_SUCCESS);
    asset = sulfur_mesh_view(mesh);
    assert_float_equal(asset->normals[asset->indices[0]].z, 1.f, .00001f);
    assert_float_equal(asset->normals[asset->indices[3]].y, 1.f, .00001f);
    sulfur_mesh_destroy(mesh);
    options.crease_radians = 2.;
    groups[1] = 3U;
    assert_int_equal(sulfur_mesh_build(&batch, &options, NULL, 0, NULL, 0, &mesh), SULFUR_STATUS_SUCCESS);
    asset = sulfur_mesh_view(mesh);
    assert_float_equal(asset->normals[asset->indices[0]].z, 1.f, .00001f);
    assert_float_equal(asset->normals[asset->indices[3]].y, 1.f, .00001f);
    uint32_t *mapping = NULL;
    const uint32_t count = asset->vertex_count;
    assert_int_equal(
        sulfur_mesh_generate_normals(mesh, SULFUR_MESH_NORMAL_RECALCULATE_SMOOTH, 2., NULL, 0, &mapping),
        SULFUR_STATUS_SUCCESS);
    for (uint32_t i = 0; i < asset->vertex_count; ++i) {
        assert_true(mapping[i] < count);
    }
    assert_float_equal(asset->normals[asset->indices[0]].y, .707107f, .00001f);
    free(mapping);
    sulfur_mesh_destroy(mesh);
}

static void test_topology_and_sections(void **state)
{
    (void)state;
    struct vertex {
        sulfur_vec3f position;
        sulfur_vec4f color;
    };
    const struct vertex interleaved[] = {{{0, 0, 0}, {1, 0, 0, 1}},
                                         {{2, 0, 0}, {1, 0, 0, 1}},
                                         {{2, 2, 0}, {0, 1, 0, 1}},
                                         {{1, .7f, 0}, {0, 1, 0, 1}},
                                         {{0, 2, 0}, {0, 0, 1, 1}}};
    const uint32_t polygon = 5, source_face = 65;
    sulfur_mesh_batch batch = {.positions =
                                   stream(interleaved, sizeof(interleaved), 5, SULFUR_MESH_ATTRIBUTE_VERTEX),
                               .colors = stream(interleaved, sizeof(interleaved), 5, SULFUR_MESH_ATTRIBUTE_VERTEX),
                               .topology = SULFUR_MESH_INPUT_POLYGONS,
                               .polygon_sizes = &polygon,
                               .polygon_count = 1,
                               .face_ids = &source_face,
                               .face_count = 1,
                               .corner_count = 5,
                               .material = UINT32_MAX,
                               .section_identity = 9,
                               .object = "object",
                               .group = "mixed"};
    batch.positions.stride = batch.colors.stride = sizeof(struct vertex);
    batch.colors.offset = offsetof(struct vertex, color);
    sulfur_mesh_builder *builder = NULL;
    const sulfur_mesh_build_options options = {.combine_sections = true};
    assert_int_equal(sulfur_mesh_builder_create(&options, NULL, 0, NULL, 0, &builder), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_mesh_builder_append(builder, &batch), SULFUR_STATUS_SUCCESS);
    batch.polygon_sizes = batch.face_ids = NULL;
    batch.polygon_count = batch.face_count = 0;
    batch.topology = SULFUR_MESH_INPUT_LINE_LOOP;
    assert_int_equal(sulfur_mesh_builder_append(builder, &batch), SULFUR_STATUS_SUCCESS);
    batch.topology = SULFUR_MESH_INPUT_POINTS;
    batch.corner_count = 1;
    assert_int_equal(sulfur_mesh_builder_append(builder, &batch), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_mesh_builder_append(builder, &batch), SULFUR_STATUS_SUCCESS);
    sulfur_mesh *mesh = NULL;
    assert_int_equal(sulfur_mesh_builder_finish(builder, &mesh), SULFUR_STATUS_SUCCESS);
    sulfur_mesh_builder_destroy(builder);
    const sulfur_mesh_asset *asset = sulfur_mesh_view(mesh);
    assert_int_equal(asset->vertex_count, 5);
    assert_int_equal(asset->index_count, 21);
    assert_int_equal(asset->section_count, 3);
    assert_int_equal(asset->sections[0].index_count, 9);
    assert_int_equal(asset->sections[1].topology, SULFUR_MESH_LINES);
    assert_int_equal(asset->sections[1].index_count, 10);
    assert_int_equal(asset->sections[2].first_index, 19);
    sulfur_mesh_mappings mappings;
    assert_int_equal(sulfur_mesh_get_mappings(mesh, &mappings), SULFUR_STATUS_SUCCESS);
    assert_int_equal(mappings.section_identities[0], 9);
    for (unsigned i = 0; i < 9U; ++i) {
        assert_int_equal(mappings.corners[i].face, 65);
    }
    sulfur_mesh_quality quality;
    const sulfur_mesh_validation validation = {.checks = SULFUR_MESH_CHECK_BOUNDS | SULFUR_MESH_CHECK_GEOMETRY,
                                               .mappings = &mappings};
    assert_int_equal(sulfur_mesh_asset_validate(asset, &validation, &quality), SULFUR_STATUS_SUCCESS);
    assert_int_equal(quality.boundary_edges, 5);
    assert_int_equal(quality.degenerate_triangles, 0);
    sulfur_mesh_destroy(mesh);
}

static void test_all_topologies(void **state)
{
    (void)state;
    const struct {
        sulfur_mesh_input_topology input;
        sulfur_mesh_topology output;
        uint32_t count, invalid_count, expanded_count;
        uint32_t corners[9];
    } cases[] = {
        {SULFUR_MESH_INPUT_POINTS, SULFUR_MESH_POINTS, 1, 0, 1, {0}},
        {SULFUR_MESH_INPUT_LINES, SULFUR_MESH_LINES, 4, 3, 4, {0, 1, 2, 3}},
        {SULFUR_MESH_INPUT_LINE_STRIP, SULFUR_MESH_LINES, 3, 1, 4, {0, 1, 1, 2}},
        {SULFUR_MESH_INPUT_LINE_LOOP, SULFUR_MESH_LINES, 2, 1, 4, {0, 1, 1, 0}},
        {SULFUR_MESH_INPUT_TRIANGLES, SULFUR_MESH_TRIANGLES, 3, 4, 3, {0, 1, 2}},
        {SULFUR_MESH_INPUT_TRIANGLE_STRIP, SULFUR_MESH_TRIANGLES, 5, 2, 9, {0, 1, 2, 2, 1, 3, 2, 3, 4}},
        {SULFUR_MESH_INPUT_TRIANGLE_FAN, SULFUR_MESH_TRIANGLES, 5, 2, 9, {0, 1, 2, 0, 2, 3, 0, 3, 4}},
    };
    const uint32_t reversed[] = {4, 3, 2, 1, 0};
    const sulfur_mesh_build_options options = {.deduplication = SULFUR_MESH_DEDUP_SOURCE};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        for (unsigned indexed = 0; indexed < 2; ++indexed) {
            sulfur_mesh_batch batch = {.topology = cases[i].input, .material = UINT32_MAX,
                .positions = stream(positions, sizeof(positions), 5, SULFUR_MESH_ATTRIBUTE_VERTEX),
                .corner_count = cases[i].count, .vertices = indexed != 0 ? reversed : NULL};
            sulfur_mesh *mesh;
            assert_int_equal(sulfur_mesh_build(&batch, &options, NULL, 0, NULL, 0, &mesh), SULFUR_STATUS_SUCCESS);
            const sulfur_mesh_asset *asset = sulfur_mesh_view(mesh);
            assert_int_equal(asset->sections[0].topology, cases[i].output);
            assert_int_equal(asset->index_count, cases[i].expanded_count);
            sulfur_mesh_mappings mappings;
            assert_int_equal(sulfur_mesh_get_mappings(mesh, &mappings), SULFUR_STATUS_SUCCESS);
            for (uint32_t j = 0; j < asset->index_count; ++j) {
                const uint32_t corner = cases[i].corners[j];
                assert_int_equal(mappings.corners[j].corner, corner);
                assert_int_equal(mappings.vertices[asset->indices[j]].position, indexed != 0 ? reversed[corner] : corner);
            }
            sulfur_mesh_destroy(mesh);
            batch.corner_count = cases[i].invalid_count;
            assert_int_equal(sulfur_mesh_build(&batch, &options, NULL, 0, NULL, 0, &mesh), SULFUR_STATUS_INVALID_ARGUMENT);
            assert_null(mesh);
        }
    }
}

static void test_multi_run_topology(void **state)
{
    (void)state;
    const uint32_t references[] = {0, 1, 2, 3, 0, 2, 4};
    const uint32_t runs[] = {4, 3};
    const uint32_t expected[] = {0, 1, 2, 2, 1, 3, 4, 5, 6};
    const sulfur_vec4f colors[] = {{1, 0, 0, 1}, {0, 1, 0, 1}};
    sulfur_mesh_batch batch = {.positions = stream(positions, sizeof(positions), 5, SULFUR_MESH_ATTRIBUTE_VERTEX),
        .colors = stream(colors, sizeof(colors), 2, SULFUR_MESH_ATTRIBUTE_RUN), .topology = SULFUR_MESH_INPUT_TRIANGLE_STRIP,
        .vertices = references, .corner_count = 7, .run_sizes = runs, .run_count = 2, .map_faces_to_runs = true,
        .material = UINT32_MAX};
    sulfur_mesh *mesh;
    assert_int_equal(sulfur_mesh_build(&batch, NULL, NULL, 0, NULL, 0, &mesh), SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_asset *asset = sulfur_mesh_view(mesh);
    assert_int_equal(asset->section_count, 1);
    assert_int_equal(asset->index_count, 9);
    sulfur_mesh_mappings mappings;
    assert_int_equal(sulfur_mesh_get_mappings(mesh, &mappings), SULFUR_STATUS_SUCCESS);
    for (uint32_t i = 0; i < 9; ++i) {
        assert_int_equal(mappings.corners[i].corner, expected[i]);
        assert_int_equal(mappings.corners[i].batch, 0);
        assert_int_equal(mappings.corners[i].face, i < 6 ? 0 : 1);
        assert_float_equal(asset->colors[asset->indices[i]].x, i < 6 ? 1.f : 0.f, 0.f);
    }
    sulfur_mesh_quality quality;
    assert_int_equal(sulfur_mesh_asset_validate(asset,
        &(sulfur_mesh_validation){.checks = SULFUR_MESH_CHECK_GEOMETRY}, &quality), SULFUR_STATUS_SUCCESS);
    assert_int_equal(quality.degenerate_triangles, 1);
    sulfur_mesh_destroy(mesh);
    batch.corner_count = 8;
    assert_int_equal(sulfur_mesh_build(&batch, NULL, NULL, 0, NULL, 0, &mesh), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(mesh);
}

static void test_processing_and_limits(void **state)
{
    (void)state;
    const uint32_t indices[] = {0, 1, 2, 4, 1, 3};
    sulfur_mesh_section sections[] = {{.index_count = 3, .material = UINT32_MAX},
                                      {.first_index = 3, .index_count = 3, .material = UINT32_MAX}};
    sulfur_mesh_asset source = {.positions = positions,
                                .vertex_count = 5,
                                .indices = indices,
                                .index_count = 6,
                                .sections = sections,
                                .section_count = 2};
    sulfur_mesh *mesh = NULL;
    assert_int_equal(sulfur_mesh_copy(&source, NULL, NULL, &mesh), SULFUR_STATUS_SUCCESS);
    uint32_t *map = NULL;
    assert_int_equal(sulfur_mesh_deduplicate(mesh, SULFUR_MESH_DEDUP_EXACT, 0., &map), SULFUR_STATUS_SUCCESS);
    assert_int_equal(map[0], map[4]);
    free(map);
    assert_int_equal(sulfur_mesh_combine_sections(mesh), SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_asset *asset = sulfur_mesh_view(mesh);
    assert_int_equal(asset->section_count, 1);
    assert_int_equal(asset->vertex_count, 4);
    const uint32_t reverse[] = {3, 2, 1, 0};
    assert_int_equal(sulfur_mesh_remap_vertices(mesh, reverse, 4), SULFUR_STATUS_SUCCESS);
    assert_int_equal(asset->indices[0], 3);
    assert_int_equal(sulfur_mesh_transform(mesh, sulfur_transform_scale_f32((sulfur_vec3f){-2, 3, 4})),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(asset->indices[1], 1);
    assert_float_equal(asset->bounds.box.min.x, -2.f, .0001f);
    assert_float_equal(asset->bounds.box.max.y, 3.f, .0001f);
    assert_float_equal(asset->bounds.box.max.z, 4.f, .0001f);
    sulfur_mesh_memory sizes;
    assert_int_equal(sulfur_mesh_get_memory(mesh, &sizes), SULFUR_STATUS_SUCCESS);
    assert_true(sizes.retained_bytes > 0U);
    sulfur_mesh_destroy(mesh);

    source.index_count = 3U;
    source.section_count = 1U;
    assert_int_equal(sulfur_mesh_copy(&source, NULL, NULL, &mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_mesh_remove_unreferenced(mesh, &map), SULFUR_STATUS_SUCCESS);
    assert_int_equal(map[3], UINT32_MAX);
    assert_int_equal(map[4], UINT32_MAX);
    assert_int_equal(sulfur_mesh_view(mesh)->vertex_count, 3);
    free(map);
    sulfur_mesh_destroy(mesh);

    sulfur_mesh_batch batch = faces();
    sulfur_mesh_build_options options = {.limits = {.max_vertices = 3}};
    assert_int_equal(sulfur_mesh_build(&batch, &options, NULL, 0, NULL, 0, &mesh), SULFUR_STATUS_INVALID_RANGE);
    assert_null(mesh);
    options.limits = (sulfur_mesh_limits){.max_work = 2};
    assert_int_equal(sulfur_mesh_build(&batch, &options, NULL, 0, NULL, 0, &mesh), SULFUR_STATUS_INVALID_RANGE);
    assert_null(mesh);
    options.limits = (sulfur_mesh_limits){.max_retained_bytes = 16};
    assert_int_equal(sulfur_mesh_build(&batch, &options, NULL, 0, NULL, 0, &mesh), SULFUR_STATUS_INVALID_RANGE);
    assert_null(mesh);
    batch.positions.byte_count = 1;
    assert_int_equal(sulfur_mesh_build(&batch, NULL, NULL, 0, NULL, 0, &mesh), SULFUR_STATUS_INVALID_RANGE);
    assert_null(mesh);

    const sulfur_vec3f close[] = {{.099f, 0, 0}, {.101f, 0, 0}, {.25f, 0, 0}};
    batch = (sulfur_mesh_batch){.positions = stream(close, sizeof(close), 3, SULFUR_MESH_ATTRIBUTE_VERTEX),
                                .corner_count = 3,
                                .topology = SULFUR_MESH_INPUT_POINTS,
                                .material = UINT32_MAX};
    options = (sulfur_mesh_build_options){.deduplication = SULFUR_MESH_DEDUP_WELD, .weld_tolerance = .01};
    assert_int_equal(sulfur_mesh_build(&batch, &options, NULL, 0, NULL, 0, &mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_mesh_view(mesh)->vertex_count, 2);
    sulfur_mesh_destroy(mesh);
}

#ifdef __linux__
static bool inject_allocation_failure;
static size_t remaining_allocations;

void *__real_malloc(size_t size);
void *__real_calloc(size_t count, size_t size);

void *__wrap_malloc(size_t size)
{
    if (inject_allocation_failure && remaining_allocations-- == 0U) {
        return NULL;
    }
    return __real_malloc(size);
}

void *__wrap_calloc(size_t count, size_t size)
{
    if (inject_allocation_failure && remaining_allocations-- == 0U) {
        return NULL;
    }
    return __real_calloc(count, size);
}

static void test_allocation_failure_cleanup(void **state)
{
    (void)state;
    const sulfur_mesh_batch batch = faces();
    const sulfur_mesh_build_options options = {.normals = SULFUR_MESH_NORMAL_RECALCULATE_FLAT};
    size_t failures = 0U;
    for (size_t i = 0U; i < 100U; ++i) {
        sulfur_mesh *mesh = NULL;
        remaining_allocations = i;
        inject_allocation_failure = true;
        const sulfur_status status = sulfur_mesh_build(&batch, &options, NULL, 0U, NULL, 0U, &mesh);
        inject_allocation_failure = false;
        if (status == SULFUR_STATUS_SUCCESS) {
            assert_non_null(mesh);
            sulfur_mesh_destroy(mesh);
            break;
        }
        assert_int_equal(status, SULFUR_STATUS_ALLOCATION_FAILED);
        assert_null(mesh);
        ++failures;
    }
    assert_true(failures > 10U && failures < 100U);
}
#endif

static void test_append_rollback(void **state)
{
    (void)state;
    sulfur_mesh_builder *builder = NULL;
    assert_int_equal(sulfur_mesh_builder_create(NULL, NULL, 0, NULL, 0, &builder), SULFUR_STATUS_SUCCESS);
    sulfur_mesh_batch batch = faces();
    assert_int_equal(sulfur_mesh_builder_append(builder, &batch), SULFUR_STATUS_SUCCESS);
    const uint32_t bad_indices[] = {0, 3, 2, 0, 1, 999};
    batch.vertices = bad_indices;
    assert_int_equal(sulfur_mesh_builder_append(builder, &batch), SULFUR_STATUS_INVALID_RANGE);
    batch = faces();
    assert_int_equal(sulfur_mesh_builder_append(builder, &batch), SULFUR_STATUS_SUCCESS);
    sulfur_mesh *mesh = NULL;
    assert_int_equal(sulfur_mesh_builder_finish(builder, &mesh), SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_asset *asset = sulfur_mesh_view(mesh);
    assert_int_equal(asset->index_count, 12U);
    assert_int_equal(asset->vertex_count, 4U);
    assert_memory_equal(asset->indices, asset->indices + 6U, 6U * sizeof(uint32_t));
    sulfur_mesh_destroy(mesh);
    sulfur_mesh_builder_destroy(builder);
}

static void test_primitive_asset_view(void **state)
{
    (void)state;
    const sulfur_primitive_options options = {.tangents = true};
    sulfur_primitive_mesh *primitive = NULL;
    assert_int_equal(sulfur_primitive_cylinder(1.f, 2.f, 8U, 2U, SULFUR_REVOLVED_ALL_SURFACES,
                                               &options, &primitive), SULFUR_STATUS_SUCCESS);
    sulfur_mesh_section sections[3] = {0};
    sulfur_mesh_asset asset = {0};
    assert_int_equal(sulfur_mesh_asset_from_primitive(primitive, sections, 2U, &asset), SULFUR_STATUS_INVALID_RANGE);
    assert_null(asset.positions);
    assert_int_equal(sulfur_mesh_asset_from_primitive(primitive, sections, 3U, &asset), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(asset.geometry.positions, primitive->positions);
    assert_ptr_equal(asset.geometry.indices, primitive->indices);
    assert_ptr_equal(asset.tangents, primitive->tangents);
    assert_ptr_equal(asset.sections, sections);
    assert_int_equal(asset.section_count, 3U);
    assert_string_equal(sections[0].group, "Side");
    assert_string_equal(sections[1].group, "Top");
    assert_string_equal(sections[2].group, "Bottom");
    for (uint32_t i = 0U; i < asset.section_count; ++i) {
        assert_int_equal(sections[i].material, UINT32_MAX);
        assert_int_equal(sections[i].topology, SULFUR_MESH_TRIANGLES);
        assert_int_equal(sections[i].geometry.first_index, primitive->sections[i].first_index);
        assert_int_equal(sections[i].index_count, primitive->sections[i].index_count);
    }
    const sulfur_mesh_validation validation = {.checks = SULFUR_MESH_CHECK_BOUNDS};
    assert_int_equal(sulfur_mesh_asset_validate(&asset, &validation, NULL), SULFUR_STATUS_SUCCESS);
    sulfur_mesh *copy = NULL;
    assert_int_equal(sulfur_mesh_copy(&asset, NULL, NULL, &copy), SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_asset *owned = sulfur_mesh_view(copy);
    assert_non_null(owned->geometry.tangents);
    assert_ptr_not_equal(owned->geometry.tangents, primitive->tangents);
    assert_memory_equal(owned->geometry.tangents, primitive->tangents, asset.vertex_count * sizeof(*asset.tangents));
    sulfur_primitive_mesh_destroy(primitive);
    assert_int_equal(sulfur_mesh_asset_validate(owned, &validation, NULL), SULFUR_STATUS_SUCCESS);
    sulfur_mesh_destroy(copy);
}

static void test_indexed_position_rebasing(void **state)
{
    (void)state;
    const double source[] = {1e12, 5, 0, 1e12 + 2, 9, 0, NAN, NAN, NAN};
    const uint32_t indices[] = {1, 0, 1};
    sulfur_vec3d origin = {0};
    sulfur_vec3f local[3] = {0};
    assert_int_equal(sulfur_mesh_rebase_f64_to_f32(source, 3, indices, 3, &origin, local), SULFUR_STATUS_SUCCESS);
    assert_true(origin.x == 1e12 + 1 && origin.y == 7 && origin.z == 0);
    assert_true(local[0].x == -1 && local[0].y == -2 && local[0].z == 0);
    assert_true(local[1].x == 1 && local[1].y == 2 && local[1].z == 0);
    assert_true(local[2].x == 0 && local[2].y == 0 && local[2].z == 0);

    const double colliding[] = {0, 0, 0, 1, 0, 0, 0x1p28, 0, 0};
    assert_int_equal(sulfur_mesh_rebase_f64_to_f32(colliding, 3, NULL, 0, &origin, local),
        SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_extra_attributes_and_tangents(void **state)
{
    (void)state;
    const sulfur_vec3f points[] = {{0,0,0},{1,0,0},{0,1,0},{-1,0,0},{5,5,0}};
    const sulfur_vec3f normals[] = {{0,0,1},{0,0,1},{0,0,1},{0,0,1},{0,0,1}};
    const sulfur_vec2f uv[] = {{0,0},{1,0},{0,1},{1,0},{0,0}};
    const sulfur_vec4f colors[] = {{1,0,0,1},{0,1,0,1},{0,0,1,1},{1,1,1,1},{.5f,.5f,.5f,1}};
    const uint32_t source_indices[] = {9,8,7,6,5};
    const uint32_t indices[] = {0,1,2,0,2,3};
    const sulfur_mesh_attribute_set sets[] = {
        {.kind = SULFUR_MESH_TEXCOORD,.set = 2,.data = uv,.source_indices = source_indices,.count = 5,.name = "UV"},
        {.kind = SULFUR_MESH_COLOR,.set = 3,.data = colors,.source_indices = source_indices,.count = 5}
    };
    const sulfur_mesh_section section = {.index_count = 6,.material = UINT32_MAX,
        .source = {.mesh = 1,.primitive = 2,.material = 3,.present = true}};
    const sulfur_mesh_asset asset = {.positions = points,.normals = normals,.vertex_count = 5,.indices = indices,
        .index_count = 6,.sections = &section,.section_count = 1,.attribute_sets = sets,.attribute_set_count = 2};
    sulfur_mesh *mesh;
    assert_int_equal(sulfur_mesh_copy(&asset,NULL,NULL,&mesh),SULFUR_STATUS_SUCCESS);
    uint32_t *removal;
    assert_int_equal(sulfur_mesh_remove_unreferenced(mesh,&removal),SULFUR_STATUS_SUCCESS);
    assert_int_equal(removal[4],UINT32_MAX);
    free(removal);
    uint32_t *map;
    const uint32_t selection[] = {2};
    assert_int_equal(sulfur_mesh_generate_tangents(mesh,selection,1,true,&map),SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_asset *view = sulfur_mesh_view(mesh);
    assert_int_equal(view->vertex_count,6);
    const uint32_t first = view->indices[0], mirror = view->indices[3];
    assert_int_not_equal(first,mirror);
    assert_int_equal(map[first],map[mirror]);
    assert_float_equal(view->tangents[first].w,1.f,.0001f);
    assert_float_equal(view->tangents[mirror].w,-1.f,.0001f);
    assert_float_equal(view->tangents[first].x,1.f,.0001f);
    assert_float_equal(view->tangents[mirror].x,-1.f,.0001f);
    assert_float_equal(view->bounds.box.max.x,1.f,.0001f);
    assert_int_equal(view->sections[0].source.material,3);
    sulfur_mesh_attribute_set mapped;
    assert_int_equal(sulfur_mesh_asset_get_attribute_set(view,SULFUR_MESH_TEXCOORD,2,&mapped),SULFUR_STATUS_SUCCESS);
    assert_string_equal(mapped.name,"UV");
    assert_int_equal(mapped.source_indices[mirror],9);
    assert_int_equal(sulfur_mesh_asset_get_attribute_set(view,SULFUR_MESH_COLOR,3,&mapped),SULFUR_STATUS_SUCCESS);
    assert_float_equal(((const sulfur_vec4f *)mapped.data)[mirror].x,1.f,.0001f);
    free(map);
    assert_int_equal(sulfur_mesh_deduplicate(mesh,SULFUR_MESH_DEDUP_EXACT,0,NULL),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_mesh_view(mesh)->vertex_count,6);
    sulfur_mesh_destroy(mesh);

    sulfur_vec2f collapsed_uv[5];
    memcpy(collapsed_uv,uv,sizeof(collapsed_uv));
    collapsed_uv[3] = (sulfur_vec2f){0,0};
    sulfur_mesh_attribute_set collapsed_sets[] = {sets[0],sets[1]};
    collapsed_sets[0].data = collapsed_uv;
    sulfur_mesh_asset collapsed = asset;
    collapsed.attribute_sets = collapsed_sets;
    assert_int_equal(sulfur_mesh_copy(&collapsed,NULL,NULL,&mesh),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_mesh_generate_tangents(mesh,selection,1,true,NULL),SULFUR_STATUS_SUCCESS);
    view = sulfur_mesh_view(mesh);
    assert_float_equal(view->tangents[view->indices[3]].w,1.f,.0001f);
    assert_float_equal(view->tangents[view->indices[5]].w,-1.f,.0001f);
    sulfur_mesh_destroy(mesh);

    assert_int_equal(sulfur_mesh_copy(&asset,NULL,&(sulfur_mesh_limits){.max_temporary_bytes = 16},&mesh),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_mesh_generate_tangents(mesh,selection,1,false,NULL),SULFUR_STATUS_INVALID_RANGE);
    assert_null(sulfur_mesh_view(mesh)->tangents);
    sulfur_mesh_destroy(mesh);
}

static void test_mapped_geometry_update(void **state)
{
    (void)state;
    const sulfur_vec3f source[] = {{0,0,0}, {1,0,0}, {0,1,0}};
    const uint32_t indices[] = {0,1,2};
    const sulfur_mesh_batch batch = {.topology = SULFUR_MESH_INPUT_TRIANGLES,
        .positions = {.data = source, .count = 3, .byte_count = sizeof(source)},
        .vertices = indices, .corner_count = 3, .material = UINT32_MAX};
    const sulfur_mesh_build_options options = {.normals = SULFUR_MESH_NORMAL_MISSING_FLAT,
        .retain_attribute_origins = true};
    sulfur_mesh *mesh;
    assert_int_equal(sulfur_mesh_build(&batch, &options, NULL, 0, NULL, 0, &mesh), SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_asset *asset = sulfur_mesh_view(mesh);
    const double update[] = {10,0,0, 11,0,0, 10,1,1};
    sulfur_vec3f positions[3], normals[3];
    assert_int_equal(sulfur_mesh_map_vertex_vectors(mesh, update, 3, false,
        (sulfur_vec3d){10,0,0}, positions, 3), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_mesh_deformed_normals(mesh, positions, asset->normals, normals, 3), SULFUR_STATUS_SUCCESS);
    for (unsigned i = 0; i < 3; ++i) {
        assert_float_equal(normals[i].x, 0, 1e-6f);
        assert_float_equal(normals[i].y, -.70710678f, 1e-6f);
        assert_float_equal(normals[i].z, .70710678f, 1e-6f);
    }
    sulfur_mesh_destroy(mesh);
}

static void test_sparse_geometry_offsets(void **state)
{
    (void)state;
    const sulfur_mesh_vertex_origin origins[] = {{.position=1},{.position=0},{.position=1}};
    const sulfur_mesh_mappings mappings = {.vertex_count=3,.attribute_origins=origins};
    const int32_t indices[] = {1,1,0};
    const double deltas[] = {1,0,0, 0,2,0};
    sulfur_vec3f source[2], positions[3];
    const sulfur_mat4d scaled = sulfur_transform_scale_f64((sulfur_vec3d){2,3,4});
    assert_int_equal(sulfur_mesh_map_sparse_offsets(&mappings,2,indices,3,deltas,2,scaled,source,positions),
        SULFUR_STATUS_SUCCESS);
    assert_true(positions[0].x == 2 && positions[0].y == 6 && positions[0].z == 0);
    assert_true(positions[1].x == 0 && positions[1].y == 0 && positions[1].z == 0);
    assert_memory_equal(&positions[0],&positions[2],sizeof(positions[0]));
    assert_int_equal(sulfur_mesh_map_sparse_offsets(&mappings,2,(int32_t[]){-1},1,deltas,1,scaled,source,positions),
        SULFUR_STATUS_INVALID_RANGE);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_mapped_geometry_update),
        cmocka_unit_test(test_sparse_geometry_offsets),
        cmocka_unit_test(test_attribute_consolidation),
        cmocka_unit_test(test_polygon_recovery_mappings),
        cmocka_unit_test(test_extra_attributes_and_tangents),
        cmocka_unit_test(test_normal_generation),
        cmocka_unit_test(test_topology_and_sections),
        cmocka_unit_test(test_all_topologies),
        cmocka_unit_test(test_multi_run_topology),
        cmocka_unit_test(test_processing_and_limits),
        cmocka_unit_test(test_append_rollback),
        cmocka_unit_test(test_primitive_asset_view),
        cmocka_unit_test(test_indexed_position_rebasing),
#ifdef __linux__
        cmocka_unit_test(test_allocation_failure_cleanup),
#endif
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
