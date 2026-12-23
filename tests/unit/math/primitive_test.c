#include <sulfur/math.h>

#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <stdlib.h>
#include <cmocka.h>

static void check_primitive(const sulfur_primitive_mesh *mesh, unsigned sections)
{
    assert_non_null(mesh);
    assert_ptr_equal(mesh->geometry.positions, mesh->positions);
    assert_ptr_equal(mesh->geometry.normals, mesh->normals);
    assert_ptr_equal(mesh->geometry.texcoords, mesh->texcoords);
    assert_ptr_equal(mesh->geometry.colors, mesh->colors);
    assert_ptr_equal(mesh->geometry.tangents, mesh->tangents);
    assert_ptr_equal(mesh->geometry.indices, mesh->indices);
    assert_int_equal(mesh->section_count, sections);
    uint32_t first = 0U;
    for (uint32_t i = 0U; i < mesh->section_count; ++i) {
        assert_int_equal(mesh->sections[i].first_index, first);
        assert_int_equal(mesh->sections[i].topology, SULFUR_MESH_TRIANGLES);
        first += mesh->sections[i].index_count;
    }
    assert_int_equal(first, mesh->geometry.index_count);
    for (uint32_t i = 0U; i < mesh->geometry.vertex_count; ++i) {
        const sulfur_vec3f n = mesh->normals[i];
        assert_float_equal(sulfur_vec3f_dot(n,n), 1.f, 1e-5f);
        assert_true(mesh->texcoords[i].x >= 0 && mesh->texcoords[i].x <= 1);
        assert_true(mesh->texcoords[i].y >= 0 && mesh->texcoords[i].y <= 1);
        if (mesh->tangents != NULL) {
            const sulfur_vec4f t = mesh->tangents[i];
            assert_float_equal(sulfur_vec3f_dot(n,(sulfur_vec3f){t.x,t.y,t.z}), 0.f, 1e-5f);
            assert_float_equal(t.x*t.x+t.y*t.y+t.z*t.z, 1.f, 1e-5f);
            assert_true(t.w == 1.f || t.w == -1.f);
        }
    }
    for (uint32_t i = 0U; i < mesh->geometry.index_count; i += 3U) {
        const uint32_t a = mesh->indices[i], b = mesh->indices[i+1U], c = mesh->indices[i+2U];
        assert_true(a < mesh->geometry.vertex_count && b < mesh->geometry.vertex_count && c < mesh->geometry.vertex_count);
        const sulfur_vec3f cross = sulfur_vec3f_cross(sulfur_vec3f_sub(mesh->positions[b],mesh->positions[a]),
            sulfur_vec3f_sub(mesh->positions[c],mesh->positions[a]));
        const sulfur_vec3f surface = sulfur_vec3f_add(mesh->normals[a],sulfur_vec3f_add(mesh->normals[b],mesh->normals[c]));
        assert_true(sulfur_vec3f_dot(cross,surface) > 0.f);
    }
}

static void test_basic_primitives(void **state)
{
    (void)state;
    sulfur_primitive_mesh *mesh = NULL;
    const sulfur_primitive_options options = {.vertex_colors = true, .color = {.5f,.7f,.2f,1.f}, .tangents = true};
    sulfur_primitive_box_description box = {2,4,6,2,3,4,SULFUR_BOX_ALL_FACES};
    assert_int_equal(sulfur_primitive_box(&box,&options,&mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 6U);
    assert_int_equal(mesh->geometry.index_count, 312U);
    assert_int_equal(mesh->geometry.vertex_count, 94U);
    assert_int_equal(mesh->sections[0].surface, SULFUR_PRIMITIVE_POSITIVE_X);
    assert_int_equal(mesh->sections[5].surface, SULFUR_PRIMITIVE_NEGATIVE_Z);
    assert_float_equal(mesh->geometry.bounds.box.min.z,-3.f,.00001f);
    assert_float_equal(mesh->colors[0].y,.7f,.00001f);
    mesh->positions[0].x = 4.f;
    assert_int_equal(sulfur_primitive_mesh_update_bounds(mesh), SULFUR_STATUS_SUCCESS);
    assert_float_equal(mesh->geometry.bounds.box.max.x,4.f,.00001f);
    sulfur_primitive_mesh_destroy(mesh);
    box.faces = SULFUR_BOX_POSITIVE_X;
    assert_int_equal(sulfur_primitive_box(&box,NULL,&mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 1U);
    assert_float_equal(mesh->geometry.bounds.box.min.x,1.f,.00001f);
    sulfur_primitive_mesh_destroy(mesh);

    assert_int_equal(sulfur_primitive_sphere(2.f,16,8,&options,&mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 1U);
    assert_int_equal(mesh->geometry.index_count,16U*7U*6U);
    assert_int_equal(mesh->geometry.vertex_count,17U*9U);
    assert_memory_equal(&mesh->positions[17],&mesh->positions[33],sizeof(sulfur_vec3f));
    assert_float_equal(mesh->texcoords[17].x,0.f,.00001f);
    assert_float_equal(mesh->texcoords[33].x,1.f,.00001f);
    assert_float_equal((float)mesh->geometry.bounds.radius,2.f,.00001f);
    sulfur_primitive_mesh_destroy(mesh);

    assert_int_equal(sulfur_primitive_cylinder(1.f,3.f,16,3,SULFUR_REVOLVED_ALL_SURFACES,&options,&mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 3U);
    assert_float_equal(mesh->normals[0].y,0.f,.00001f);
    assert_int_equal(mesh->geometry.vertex_count, 8U*17U);
    assert_int_equal(mesh->geometry.index_count, 16U*4U*6U);
    assert_int_equal(mesh->sections[0].surface, SULFUR_PRIMITIVE_SIDE);
    assert_int_equal(mesh->sections[1].surface, SULFUR_PRIMITIVE_TOP);
    assert_int_equal(mesh->sections[2].surface, SULFUR_PRIMITIVE_BOTTOM);
    assert_float_equal(mesh->normals[4U*17U].y,1.f,.00001f);
    sulfur_primitive_mesh_destroy(mesh);
    assert_int_equal(sulfur_primitive_cone(2.f,3.f,16,3,SULFUR_REVOLVED_ALL_SURFACES,&options,&mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 2U);
    assert_float_equal(mesh->normals[0].y,.5547002f,.00001f);
    sulfur_primitive_mesh_destroy(mesh);
    const sulfur_primitive_frustum_description frustum = {0.f,1.f,2.f,16,2,SULFUR_REVOLVED_SIDE|SULFUR_REVOLVED_TOP};
    assert_int_equal(sulfur_primitive_frustum(&frustum,NULL,&mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 2U);
    assert_float_equal(mesh->normals[0].y,-.4472136f,.00001f);
    sulfur_primitive_mesh_destroy(mesh);
}

static void test_other_primitives(void **state)
{
    (void)state;
    sulfur_primitive_mesh *mesh = NULL;
    sulfur_primitive_plane_description plane = {4,2,3,2,{0,1,0},{0,0,-1},true};
    assert_int_equal(sulfur_primitive_plane(&plane,NULL,&mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 2U);
    assert_float_equal(mesh->normals[0].y,1.f,.00001f);
    assert_float_equal(mesh->normals[12].y,-1.f,.00001f);
    sulfur_primitive_mesh_destroy(mesh);
    plane.up = plane.normal;
    assert_int_equal(sulfur_primitive_plane(&plane,NULL,&mesh), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(mesh);
    sulfur_primitive_disk_description disk = {1,2,2,16,0.,1.5707963267948966};
    assert_int_equal(sulfur_primitive_disk(&disk,NULL,&mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 1U);
    assert_float_equal(mesh->geometry.bounds.box.min.z,-2.f,.00001f);
    assert_float_equal(mesh->geometry.bounds.box.max.x,2.f,.00001f);
    sulfur_primitive_mesh_destroy(mesh);
    disk.inner_radius = 0;
    assert_int_equal(sulfur_primitive_disk(&disk,NULL,&mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 1U);
    assert_int_equal(mesh->geometry.index_count,144U);
    sulfur_primitive_mesh_destroy(mesh);

    assert_int_equal(sulfur_primitive_torus(2,1,16,8,NULL,&mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 1U);
    assert_memory_equal(mesh->positions,mesh->positions+8U*17U,17U*sizeof(sulfur_vec3f));
    assert_float_equal(mesh->geometry.bounds.box.max.x,3.f,.00001f);
    sulfur_primitive_mesh_destroy(mesh);
    assert_int_equal(sulfur_primitive_capsule(1,2,16,4,NULL,&mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 1U);
    assert_float_equal(mesh->geometry.bounds.box.max.y,2.f,.00001f);
    assert_float_equal(mesh->normals[4U*17U].y,0.f,.00001f);
    assert_float_equal(mesh->normals[5U*17U].y,0.f,.00001f);
    sulfur_primitive_mesh_destroy(mesh);
    assert_int_equal(sulfur_primitive_capsule(1,0,16,4,NULL,&mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 1U);
    sulfur_primitive_mesh_destroy(mesh);
    assert_int_equal(sulfur_primitive_ellipsoid((sulfur_vec3f){2,3,4},16,8,NULL,&mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 1U);
    const unsigned sample = 17U*5U+2U;
    const sulfur_vec3f p = mesh->positions[sample];
    sulfur_vec3f n;
    assert_int_equal(sulfur_vec3f_normalize((sulfur_vec3f){p.x/4.f,p.y/9.f,p.z/16.f},&n), SULFUR_STATUS_SUCCESS);
    assert_float_equal(sulfur_vec3f_dot(n,mesh->normals[sample]),1.f,.00001f);
    sulfur_primitive_mesh_destroy(mesh);
    assert_int_equal(sulfur_primitive_torus(2,1,65535,65535,NULL,&mesh), SULFUR_STATUS_INVALID_RANGE);
    assert_null(mesh);
}

static void test_elevation_primitive(void **state)
{
    (void)state;
    const float heights[] = {0,0,0, 0,1,0};
    const sulfur_vec4f colors[] = {{1,0,0,1},{0,1,0,1},{0,0,1,1},{1,1,0,1},{1,0,1,1},{0,1,1,1}};
    sulfur_primitive_elevation_description desc = {.samples=heights,.sample_count=6,.columns=3,.rows=2,
        .spacing_x=2,.spacing_z=1,.height_scale=2,.colors=colors,.color_count=6};
    sulfur_primitive_mesh *mesh = NULL;
    assert_int_equal(sulfur_primitive_elevation_grid(&desc,NULL,&mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 1U);
    assert_int_equal(mesh->geometry.index_count,12U);
    assert_int_equal(mesh->geometry.vertex_count,6U);
    assert_float_equal(mesh->geometry.bounds.box.max.y,2.f,.00001f);
    float forward_y = 0.f;
    for (uint32_t i = 0U; i < mesh->geometry.vertex_count; ++i) {
        if (mesh->positions[i].x == -2.f && mesh->positions[i].z == .5f) {
            forward_y = mesh->normals[i].y;
            assert_float_equal(mesh->colors[i].x, 1.f, .00001f);
        }
    }
    sulfur_primitive_mesh_destroy(mesh);
    desc.diagonal = SULFUR_ELEVATION_DIAGONAL_BACKWARD;
    assert_int_equal(sulfur_primitive_elevation_grid(&desc,NULL,&mesh), SULFUR_STATUS_SUCCESS);
    for (uint32_t i = 0U; i < mesh->geometry.vertex_count; ++i) {
        if (mesh->positions[i].x == -2.f && mesh->positions[i].z == .5f) {
            assert_true(forward_y > mesh->normals[i].y);
        }
    }
    sulfur_primitive_mesh_destroy(mesh);
    desc.diagonal = SULFUR_ELEVATION_DIAGONAL_ALTERNATING;
    desc.flat_normals = true;
    assert_int_equal(sulfur_primitive_elevation_grid(&desc,NULL,&mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 1U);
    assert_int_equal(mesh->geometry.vertex_count,12U);
    sulfur_primitive_mesh_destroy(mesh);
    desc.color_count = 5U;
    assert_int_equal(sulfur_primitive_elevation_grid(&desc,NULL,&mesh), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(mesh);
}

static void test_elevation_frame(void **state)
{
    (void)state;
    const float heights[] = {0,1,2,-1,0,1};
    const sulfur_vec3f positions[] = {{0,0,0},{2,1,0},{4,2,0},{0,-1,3},{2,0,3},{4,1,3}};
    const uint32_t indices[][12] = {
        {0,3,1,3,4,1,1,4,2,4,5,2}, {0,4,1,0,3,4,1,5,2,1,4,5}, {0,3,1,3,4,1,1,5,2,1,4,5},
    };
    sulfur_elevation_frame frame = {.column = {1,0,0}, .row = {0,0,1}, .up = {0,1,0}};
    sulfur_primitive_elevation_description desc = {.samples = heights, .sample_count = 6, .columns = 3, .rows = 2,
        .spacing_x = 2, .spacing_z = 3, .height_scale = 1, .frame = &frame, .retain_sources = true,
        .topology_only = true};
    sulfur_primitive_mesh *mesh = NULL;
    for (unsigned diagonal = 0; diagonal < 3; ++diagonal) {
        desc.diagonal = (sulfur_elevation_diagonal)diagonal;
        assert_int_equal(sulfur_primitive_elevation_grid(&desc, NULL, &mesh), SULFUR_STATUS_SUCCESS);
        assert_int_equal(mesh->geometry.vertex_count, 6);
        assert_int_equal(mesh->geometry.index_count, 12);
        assert_null(mesh->geometry.normals);
        assert_memory_equal(mesh->positions, positions, sizeof(positions));
        assert_memory_equal(mesh->indices, indices[diagonal], sizeof(indices[diagonal]));
        for (uint32_t i = 0; i < 6; ++i) {
            assert_int_equal(mesh->source_vertices[i], i);
            assert_float_equal(mesh->texcoords[i].x, (i % 3) * .5, 1e-6);
            assert_float_equal(mesh->texcoords[i].y, i < 3 ? 0 : 1, 1e-6);
        }
        for (uint32_t i = 0; i < 4; ++i) {
            assert_int_equal(mesh->source_cells[i], i / 2);
        }
        assert_float_equal(mesh->geometry.bounds.box.min.y, -1, 1e-6);
        assert_float_equal(mesh->geometry.bounds.box.max.x, 4, 1e-6);
        assert_float_equal(mesh->geometry.bounds.box.max.z, 3, 1e-6);
        sulfur_primitive_mesh_destroy(mesh);
    }
    frame = (sulfur_elevation_frame){.origin = {5,6,7}, .column = {0,0,1}, .row = {0,1,0}, .up = {1,0,0}};
    assert_int_equal(sulfur_primitive_elevation_grid(&desc, NULL, &mesh), SULFUR_STATUS_SUCCESS);
    assert_float_equal(mesh->positions[5].x, 6, 1e-6);
    assert_float_equal(mesh->positions[5].y, 9, 1e-6);
    assert_float_equal(mesh->positions[5].z, 11, 1e-6);
    sulfur_primitive_mesh_destroy(mesh);
    frame.row = frame.column;
    assert_int_equal(sulfur_primitive_elevation_grid(&desc, NULL, &mesh), SULFUR_STATUS_INVALID_ARGUMENT);
    frame = (sulfur_elevation_frame){.column = {1,0,0}, .row = {0,0,1}, .up = {0,1,0}};
    desc.max_working_bytes = 32;
    assert_int_equal(sulfur_primitive_elevation_grid(&desc, NULL, &mesh), SULFUR_STATUS_INVALID_RANGE);
    frame.origin.x = 1e20f;
    desc.max_working_bytes = 0;
    assert_int_equal(sulfur_primitive_elevation_grid(&desc, NULL, &mesh), SULFUR_STATUS_INVALID_RANGE);
    frame.origin.x = 0;
    const float folded[] = {0,0,2, 0,0,2};
    desc.samples = folded;
    desc.topology_only = false;
    desc.use_crease_angle = true;
    for (unsigned reversal = 0; reversal < 2; ++reversal) {
        desc.reverse_winding = reversal != 0;
        for (unsigned smooth = 0; smooth < 2; ++smooth) {
            desc.crease_radians = smooth ? 1.0 : .5;
            assert_int_equal(sulfur_primitive_elevation_grid(&desc, NULL, &mesh), SULFUR_STATUS_SUCCESS);
            assert_int_equal(mesh->geometry.vertex_count, smooth ? 6 : 8);
            assert_int_equal(mesh->geometry.index_count, 12);
            for (uint32_t i = 0; i < mesh->geometry.vertex_count; ++i) {
                assert_true(reversal ? mesh->normals[i].y < 0 : mesh->normals[i].y > 0);
                assert_true(mesh->source_vertices[i] < 6);
            }
            sulfur_primitive_mesh_destroy(mesh);
        }
    }
}

static const sulfur_vec2d square_profile[] = {{1,1},{1,-1},{-1,-1},{-1,1},{1,1}};
static const sulfur_vec3d upright_spine[] = {{0,0,0},{0,1,0}};

static void test_extrusion_primitive(void **state)
{
    (void)state;
    sulfur_primitive_extrusion_description desc = {.cross_section = square_profile, .cross_section_count = 5,
        .spine = upright_spine, .spine_count = 2, .closed_profile = true, .begin_cap = true, .end_cap = true,
        .retain_sources = true};
    sulfur_primitive_mesh *mesh;
    assert_int_equal(sulfur_primitive_extrusion(&desc, NULL, &mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 3);
    assert_int_equal(mesh->geometry.index_count, 36);
    assert_int_equal(mesh->sections[0].surface, SULFUR_PRIMITIVE_SIDE);
    assert_int_equal(mesh->sections[0].geometry.index_count, 24);
    assert_int_equal(mesh->sections[1].surface, SULFUR_PRIMITIVE_BOTTOM);
    assert_int_equal(mesh->sections[2].surface, SULFUR_PRIMITIVE_TOP);
    const sulfur_aabbf bounds = mesh->geometry.bounds.box;
    assert_float_equal(bounds.min.x, -1, 1e-6);
    assert_float_equal(bounds.min.y, 0, 1e-6);
    assert_float_equal(bounds.min.z, -1, 1e-6);
    assert_float_equal(bounds.max.x, 1, 1e-6);
    assert_float_equal(bounds.max.y, 1, 1e-6);
    assert_float_equal(bounds.max.z, 1, 1e-6);
    unsigned distinct = 0;
    for (uint32_t i = 0; i < mesh->geometry.vertex_count; ++i) {
        bool seen = false;
        for (uint32_t j = 0; j < i; ++j) {
            seen |= mesh->position_ids[i] == mesh->position_ids[j];
        }
        distinct += !seen;
    }
    assert_int_equal(distinct, 8);
    for (uint32_t i = 24; i < 36; ++i) {
        const uint32_t vertex = mesh->indices[i];
        assert_float_equal(mesh->normals[vertex].y, i < 30 ? -1 : 1, 1e-6);
        assert_float_equal(mesh->texcoords[vertex].x, (mesh->positions[vertex].x + 1) * .5, 1e-6);
        assert_float_equal(mesh->texcoords[vertex].y, (mesh->positions[vertex].z + 1) * .5, 1e-6);
    }
    sulfur_primitive_mesh_destroy(mesh);
    for (unsigned caps = 0; caps < 4; ++caps) {
        desc.begin_cap = (caps & 1) != 0;
        desc.end_cap = (caps & 2) != 0;
        desc.reverse_winding = true;
        assert_int_equal(sulfur_primitive_extrusion(&desc, NULL, &mesh), SULFUR_STATUS_SUCCESS);
        assert_int_equal(mesh->geometry.index_count, 24 + 6 * (desc.begin_cap + desc.end_cap));
        assert_float_equal(mesh->normals[mesh->indices[0]].x, -1, 1e-6);
        if (desc.begin_cap) {
            assert_float_equal(mesh->normals[mesh->indices[24]].y, 1, 1e-6);
        }
        sulfur_primitive_mesh_destroy(mesh);
    }
    desc.max_indices = 25;
    assert_int_equal(sulfur_primitive_extrusion(&desc, NULL, &mesh), SULFUR_STATUS_INVALID_RANGE);
    assert_null(mesh);
    desc.max_indices = 0;
    desc.max_working_bytes = 128;
    assert_int_equal(sulfur_primitive_extrusion(&desc, NULL, &mesh), SULFUR_STATUS_INVALID_RANGE);
    desc.max_working_bytes = 0;
    desc.max_retained_bytes = 128;
    assert_int_equal(sulfur_primitive_extrusion(&desc, NULL, &mesh), SULFUR_STATUS_INVALID_RANGE);
    assert_null(mesh);
}

static void test_extrusion_frames_and_seams(void **state)
{
    (void)state;
    const sulfur_vec2d profile[] = {{1,1},{1,-1},{-1,-1},{-1,1}};
    const sulfur_vec3d spines[][5] = {
        {{0,0,0},{3,0,0}}, {{0,0,0},{0,-2,0}},
        {{0,0,0},{0,1,0},{0,3,0},{2,3,0},{3,2,0}},
        {{0,0,0},{0,2,0},{2,2,0},{2,0,0},{0,0,0}},
    };
    const uint32_t counts[] = {2,2,5,5};
    sulfur_primitive_extrusion_description desc = {.cross_section = profile, .cross_section_count = 4,
        .closed_profile = true, .retain_sources = true, .crease_radians = SULFUR_MATH_PI_F64};
    for (unsigned j = 0; j < 4; ++j) {
        desc.spine = spines[j];
        desc.spine_count = counts[j];
        desc.closed_spine = j == 3;
        sulfur_primitive_mesh *mesh;
        assert_int_equal(sulfur_primitive_extrusion(&desc, NULL, &mesh), SULFUR_STATUS_SUCCESS);
        assert_non_null(mesh);
        assert_int_equal(mesh->section_count, 1);
        bool u_seam = false, v_seam = false, first_vertex = false;
        for (uint32_t i = 0; i < mesh->geometry.vertex_count; ++i) {
            if (mesh->source_vertices[i] == 0 && mesh->texcoords[i].x == 0) {
                first_vertex = true;
                if (j == 0) {
                    assert_float_equal(mesh->positions[i].x, 0, 1e-6);
                    assert_float_equal(mesh->positions[i].y, -1, 1e-6);
                } else if (j == 1) {
                    assert_float_equal(mesh->positions[i].x, -1, 1e-6);
                    assert_float_equal(mesh->positions[i].z, 1, 1e-6);
                }
            }
            for (uint32_t k = i + 1; k < mesh->geometry.vertex_count; ++k) {
                if (mesh->position_ids[i] != mesh->position_ids[k]) {
                    continue;
                }
                if (mesh->texcoords[i].x != mesh->texcoords[k].x) {
                    u_seam = true;
                }
                if (mesh->texcoords[i].y != mesh->texcoords[k].y) {
                    v_seam = true;
                }
            }
        }
        assert_true(first_vertex);
        assert_true(u_seam);
        assert_int_equal(v_seam, j == 3);
        sulfur_primitive_mesh_destroy(mesh);
    }

    sulfur_primitive_mesh *mesh;
    desc.spine_count = 4;
    desc.begin_cap = desc.end_cap = true;
    assert_int_equal(sulfur_primitive_extrusion(&desc, NULL, &mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(mesh->section_count, 3);
    assert_int_equal(mesh->sections[1].geometry.index_count, 6);
    assert_int_equal(mesh->sections[2].geometry.index_count, 6);
    sulfur_primitive_mesh_destroy(mesh);
    desc.begin_cap = desc.end_cap = false;

    const sulfur_vec3d coincident[] = {{0,0,0},{0,0,0},{0,2,0}};
    const sulfur_vec2d scales[] = {{1,1},{.7,.7},{.5,.5}};
    const sulfur_vec4d orientations[] = {{0,0,1,0},{0,1,0,.35},{1,0,0,SULFUR_MATH_PI_F64 * .5}};
    desc.spine = coincident;
    desc.spine_count = 3;
    desc.scales = scales;
    desc.scale_count = 3;
    desc.orientations = orientations;
    desc.orientation_count = 3;
    desc.closed_spine = false;
    desc.crease_radians = 0;
    assert_int_equal(sulfur_primitive_extrusion(&desc, NULL, &mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(mesh->geometry.index_count, 48);
    bool tilted = false;
    for (uint32_t i = 0; i < mesh->geometry.vertex_count; ++i) {
        if (mesh->source_vertices[i] == 8) {
            tilted = true;
            assert_float_equal(mesh->positions[i].x, .5, 1e-6);
            assert_float_equal(mesh->positions[i].y, 1.5, 1e-6);
            assert_float_equal(mesh->positions[i].z, 0, 1e-6);
        }
    }
    assert_true(tilted);
    sulfur_primitive_mesh_destroy(mesh);
    desc.scales = NULL;
    desc.scale_count = 0;
    desc.orientations = NULL;
    desc.orientation_count = 0;
    assert_int_equal(sulfur_primitive_extrusion(&desc, NULL, &mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(mesh->geometry.index_count, 24);
    sulfur_primitive_mesh_destroy(mesh);
    desc.spine_count = 2;
    assert_int_equal(sulfur_primitive_extrusion(&desc, NULL, &mesh), SULFUR_STATUS_SUCCESS);
    assert_null(mesh);

    const sulfur_vec3d tapered[] = {{0,0,0},{0,1,0}};
    const sulfur_vec2d tip[] = {{1,1},{0,0}};
    desc.spine = tapered;
    desc.scales = tip;
    desc.scale_count = 2;
    desc.closed_spine = false;
    assert_int_equal(sulfur_primitive_extrusion(&desc, NULL, &mesh), SULFUR_STATUS_SUCCESS);
    assert_non_null(mesh);
    assert_true(mesh->geometry.index_count > 0);
    bool pinched = false;
    for (uint32_t i = 0; i < mesh->geometry.vertex_count; ++i) {
        if (mesh->source_vertices[i] >= 4) {
            pinched = true;
            assert_float_equal(mesh->positions[i].x, 0, 1e-6);
            assert_float_equal(mesh->positions[i].y, 1, 1e-6);
            assert_float_equal(mesh->positions[i].z, 0, 1e-6);
        }
    }
    assert_true(pinched);
    sulfur_primitive_mesh_destroy(mesh);
}

static void test_extrusion_concave_cap(void **state)
{
    (void)state;
    const sulfur_vec2d profile[] = {{0,0},{0,2},{1,2},{1,1},{3,1},{3,0}};
    sulfur_primitive_extrusion_description desc = {.cross_section = profile, .cross_section_count = 6,
        .spine = upright_spine, .spine_count = 2, .end_cap = true};
    sulfur_primitive_mesh *mesh;
    assert_int_equal(sulfur_primitive_extrusion(&desc, NULL, &mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(mesh->geometry.index_count, 42);
    assert_int_equal(mesh->sections[1].surface, SULFUR_PRIMITIVE_TOP);
    assert_int_equal(mesh->sections[1].geometry.index_count, 12);
    double area = 0;
    for (uint32_t i = 30; i < 42; i += 3) {
        sulfur_vec3f triangle[3];
        for (uint32_t j = 0; j < 3; ++j) {
            const uint32_t vertex = mesh->indices[i + j];
            triangle[j] = mesh->positions[vertex];
            assert_float_equal(mesh->normals[vertex].y, 1, 1e-6);
            assert_float_equal(mesh->texcoords[vertex].y, triangle[j].z / 3, 1e-6);
        }
        sulfur_vec3d normal_area;
        assert_int_equal(sulfur_face_area_f32(triangle, 3, &normal_area), SULFUR_STATUS_SUCCESS);
        area += normal_area.y * .5;
    }
    assert_float_equal(area, 4, 1e-6);
    sulfur_primitive_mesh_destroy(mesh);
    const sulfur_vec2d invalid[] = {{0,0},{2,2},{0,2},{2,0}};
    desc.cross_section = invalid;
    desc.cross_section_count = 4;
    assert_int_equal(sulfur_primitive_extrusion(&desc, NULL, &mesh), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(mesh);
}

static bool extrusion_cancel(void *user)
{
    return *(bool *)user;
}

static void test_extrusion_cap_policies(void **state)
{
    (void)state;
    const sulfur_vec2d touching[] = {{0,0},{-2,-1},{-2,1},{0,0},{2,1},{2,-1},{0,0},{0,0}};
    sulfur_primitive_extrusion_description desc = {.cross_section = touching, .cross_section_count = 8,
        .spine = upright_spine, .spine_count = 2, .closed_profile = true,
        .begin_cap = true, .end_cap = true, .retain_sources = true};
    sulfur_extrusion_options policy = {0};
    sulfur_extrusion_result result;
    sulfur_primitive_mesh *mesh;
    assert_int_equal(sulfur_primitive_extrusion_ex(&desc,NULL,&policy,&mesh,&result),SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(mesh);
    assert_int_equal(result.failure,SULFUR_EXTRUSION_BEGIN_CAP);
    assert_int_equal(result.cap_failure[0],SULFUR_POLYGON_INTERSECTING_BOUNDARY);

    policy.split_touching_caps = true;
    const sulfur_primitive_options options = {.tangents = true};
    assert_int_equal(sulfur_primitive_extrusion_ex(&desc,&options,&policy,&mesh,&result),SULFUR_STATUS_SUCCESS);
    check_primitive(mesh,3);
    assert_int_equal(result.split_caps,3);
    assert_int_equal(result.omitted_caps,0);
    assert_int_equal(mesh->geometry.index_count,48);
    assert_int_equal(mesh->sections[0].geometry.index_count,36);
    assert_int_equal(mesh->sections[1].geometry.index_count,6);
    assert_int_equal(mesh->sections[2].geometry.index_count,6);
    assert_non_null(mesh->geometry.tangents);
    for (unsigned end = 0; end < 2; ++end) {
        const sulfur_primitive_section *section = &mesh->sections[1U + end];
        unsigned signs = 0;
        for (uint32_t i = 0; i < section->geometry.index_count; ++i) {
            const uint32_t at = section->geometry.first_index + i;
            const uint32_t vertex = mesh->indices[at], source = mesh->source_vertices[vertex];
            assert_int_equal(mesh->source_cells[at / 3U],UINT32_MAX - end);
            assert_int_equal(source / 8U,end);
            signs |= 1U << (mesh->positions[vertex].x < 0);
            assert_float_equal(mesh->normals[vertex].y,end != 0 ? 1 : -1,1e-6);
            assert_float_equal(mesh->texcoords[vertex].x,(touching[source % 8U].x + 2) / 4,1e-6);
        }
        assert_int_equal(signs,3);
    }
    sulfur_primitive_mesh_destroy(mesh);

    const sulfur_vec2d crossed[] = {{0,0},{2,2},{0,2},{2,0},{0,0}};
    desc.cross_section = crossed;
    desc.cross_section_count = 5;
    policy.omit_invalid_caps = true;
    assert_int_equal(sulfur_primitive_extrusion_ex(&desc,NULL,&policy,&mesh,&result),SULFUR_STATUS_SUCCESS);
    check_primitive(mesh,1);
    assert_int_equal(result.omitted_caps,3);
    assert_int_equal(result.split_caps,0);
    assert_int_equal(mesh->geometry.index_count,24);
    sulfur_primitive_mesh_destroy(mesh);
    policy.max_polygon_work = 2;
    assert_int_equal(sulfur_primitive_extrusion_ex(&desc,NULL,&policy,&mesh,&result),SULFUR_STATUS_INVALID_RANGE);
    assert_null(mesh);
    assert_int_equal(result.polygon_failure,SULFUR_POLYGON_WORK_LIMIT);
    const bool cancel = true;
    policy.cancelled = extrusion_cancel;
    policy.cancel_user = (void *)&cancel;
    assert_int_equal(sulfur_primitive_extrusion_ex(&desc,NULL,&policy,&mesh,&result),SULFUR_STATUS_RESOURCE_BUSY);
    assert_null(mesh);
    assert_int_equal(result.failure,SULFUR_EXTRUSION_CANCELLED);
}

static void test_extrusion_coordinate_precision(void **state)
{
    (void)state;
    const double scales[] = {1e-30,1e30};
    for (unsigned i = 0; i < 2; ++i) {
        const double scale = scales[i];
        const sulfur_vec2d profile[] = {{0,0},{0,scale},{scale,scale},{scale,0}};
        const sulfur_vec3d spine[] = {{0,0,0},{scale,scale,0}};
        const sulfur_primitive_extrusion_description desc = {.cross_section = profile,.cross_section_count = 4,
            .spine = spine,.spine_count = 2,.begin_cap = true,.end_cap = true};
        sulfur_primitive_mesh *mesh;
        assert_int_equal(sulfur_primitive_extrusion(&desc,NULL,&mesh),SULFUR_STATUS_SUCCESS);
        assert_int_equal(mesh->geometry.index_count,30);
        sulfur_primitive_mesh_destroy(mesh);
    }
    const sulfur_vec3d placed[] = {{1e10,0,0},{1e10,1,0}};
    sulfur_primitive_extrusion_description desc = {.cross_section = square_profile,.cross_section_count = 5,
        .spine = placed,.spine_count = 2,.begin_cap = true,.end_cap = true,.closed_profile = true};
    sulfur_extrusion_result result;
    sulfur_primitive_mesh *mesh;
    assert_int_equal(sulfur_primitive_extrusion_ex(&desc,NULL,NULL,&mesh,&result),SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(result.failure,SULFUR_EXTRUSION_PRECISION);
    assert_null(mesh);
    desc.origin = placed[0];
    assert_int_equal(sulfur_primitive_extrusion_ex(&desc,NULL,NULL,&mesh,&result),SULFUR_STATUS_SUCCESS);
    check_primitive(mesh,3);
    sulfur_primitive_mesh_destroy(mesh);

    const sulfur_vec3d bent[] = {{0,0,0},{0,1,0},{2,2,0}};
    const sulfur_vec2d wide[] = {{2,1}};
    desc.spine = bent;
    desc.spine_count = 3;
    desc.origin = (sulfur_vec3d){0};
    desc.scales = wide;
    desc.scale_count = 1;
    desc.retain_sources = true;
    assert_int_equal(sulfur_primitive_extrusion_ex(&desc,NULL,NULL,&mesh,&result),SULFUR_STATUS_SUCCESS);
    assert_true(result.split_side_cells > 0);
    unsigned crossing_vertices = 0;
    for (uint32_t i = 0; i < mesh->geometry.vertex_count; ++i)
        crossing_vertices += mesh->source_vertices[i] == UINT32_MAX;
    assert_int_equal(crossing_vertices,result.split_side_cells * 2U);
    check_primitive(mesh,3);
    sulfur_primitive_mesh_destroy(mesh);
}

static void test_oriented_tangents_and_invalid_inputs(void **state)
{
    (void)state;
    const sulfur_primitive_options tangent_options = {.tangents = true};
    sulfur_primitive_plane_description plane = {4.f, 2.f, 2U, 1U, {0, 1, 0}, {0, 0, -1}, true};
    sulfur_primitive_mesh *mesh = NULL;
    assert_int_equal(sulfur_primitive_plane(&plane, &tangent_options, &mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(mesh->geometry.vertex_count, 12U);
    assert_int_equal(mesh->geometry.index_count, 24U);
    check_primitive(mesh, 2U);
    for (uint32_t i = 0U; i < mesh->geometry.vertex_count; ++i) {
        const float side = i < 6U ? 1.f : -1.f;
        const sulfur_vec4f t = mesh->tangents[i];
        assert_float_equal(mesh->normals[i].y, side, 1e-6f);
        assert_float_equal(t.x, side, 1e-6f);
        assert_float_equal(t.y, 0.f, 1e-6f);
        assert_float_equal(t.z, 0.f, 1e-6f);
        assert_float_equal(t.w, 1.f, 1e-6f);
    }
    assert_float_equal(mesh->texcoords[0].x, 0.f, 1e-6f);
    assert_float_equal(mesh->texcoords[5].x, 1.f, 1e-6f);
    assert_float_equal(mesh->texcoords[5].y, 1.f, 1e-6f);
    mesh->positions[0].x = NAN;
    assert_int_equal(sulfur_primitive_mesh_update_bounds(mesh), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_primitive_mesh_destroy(mesh);
    sulfur_primitive_mesh_destroy(NULL);
    assert_int_equal(sulfur_primitive_mesh_update_bounds(NULL), SULFUR_STATUS_INVALID_ARGUMENT);

    plane.normal = (sulfur_vec3f){0};
    assert_int_equal(sulfur_primitive_plane(&plane, NULL, &mesh), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(mesh);
    assert_int_equal(sulfur_primitive_sphere(0.f, 16U, 8U, NULL, &mesh), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_primitive_sphere(NAN, 16U, 8U, NULL, &mesh), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_primitive_sphere(1.f, 2U, 8U, NULL, &mesh), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_primitive_sphere(1.f, 16U, 8U, NULL, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_primitive_cone(1.f, 1.f, 16U, 1U, SULFUR_REVOLVED_TOP, NULL, &mesh),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(mesh);
    const sulfur_primitive_options invalid_color = {.vertex_colors = true, .color = {1.f, 1.f, -1.f, 1.f}};
    assert_int_equal(sulfur_primitive_sphere(1.f, 16U, 8U, &invalid_color, &mesh), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(mesh);

    const sulfur_primitive_box_description box = {1.f, 1.f, 1.f, 65535U, 65535U, 65535U, SULFUR_BOX_ALL_FACES};
    assert_int_equal(sulfur_primitive_box(&box, NULL, &mesh), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_primitive_sphere(1.f, 65536U, 8U, NULL, &mesh), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_primitive_capsule(1.f, 2.f, 65535U, 65535U, NULL, &mesh), SULFUR_STATUS_INVALID_RANGE);
    assert_null(mesh);
    assert_int_equal(sulfur_primitive_sphere(1.f, 65535U, 2U, NULL, &mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(mesh->geometry.vertex_count, 65536U * 3U);
    assert_int_equal(mesh->geometry.index_count, 65535U * 6U);
    sulfur_primitive_mesh_destroy(mesh);
}

#ifdef __linux__
static bool fail_allocation;
static unsigned remaining_allocations;

void *__real_calloc(size_t count, size_t size);
void *__wrap_calloc(size_t count, size_t size)
{
    if (fail_allocation && remaining_allocations-- == 0U) {
        fail_allocation = false;
        return NULL;
    }
    return __real_calloc(count, size);
}

static void test_primitive_allocation_failures(void **state)
{
    (void)state;
    const float samples[] = {0, 1, 2, 3};
    const sulfur_primitive_elevation_description grid = {.samples = samples, .sample_count = 4U, .columns = 2U, .rows = 2U,
        .spacing_x = 1.f, .spacing_z = 1.f, .height_scale = 1.f};
    const sulfur_primitive_options options = {.vertex_colors = true, .color = {1, 1, 1, 1}, .tangents = true};
    for (unsigned i = 0U; i < 64U; ++i) {
        sulfur_primitive_mesh *mesh = NULL;
        remaining_allocations = i;
        fail_allocation = true;
        const sulfur_status status = sulfur_primitive_elevation_grid(&grid, &options, &mesh);
        fail_allocation = false;
        if (status == SULFUR_STATUS_SUCCESS) {
            assert_true(i > 16U);
            check_primitive(mesh, 1U);
            sulfur_primitive_mesh_destroy(mesh);
            return;
        }
        assert_int_equal(status, SULFUR_STATUS_ALLOCATION_FAILED);
        assert_null(mesh);
    }
    fail();
}
#endif

static void test_nurbs_curves(void **state)
{
    (void)state;
    const double linear[] = {0, 0, 1, 1};
    const sulfur_vec3d line[] = {{0,0,0},{4,2,0}};
    sulfur_nurbs_curve curve = {.axis = {linear, 2, 2, 4}, .control_points = line};
    sulfur_nurbs_curve_result value;
    assert_int_equal(sulfur_nurbs_curve_evaluate_f64(&curve, .25, &value), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(value.position.x - 1) < 1e-13 && fabs(value.position.y - .5) < 1e-13);
    assert_true(fabs(value.derivative.x - 4) < 1e-13 && fabs(value.derivative.y - 2) < 1e-13);
    assert_int_equal(sulfur_nurbs_curve_evaluate_f64(&curve, -.01, &value), SULFUR_STATUS_INVALID_RANGE);
    const double quadratic[] = {0,0,0,1,1,1};
    const sulfur_vec3d quarter[] = {{1,0,0},{1,1,0},{0,1,0}};
    const double weights[] = {1,.7071067811865475244,1};
    curve = (sulfur_nurbs_curve){.axis = {quadratic,3,3,6}, .control_points = quarter,
        .weights = weights, .weight_count = 3};
    const double parameters[] = {0,.2,.5,.7,1};
    sulfur_nurbs_curve_result result[5];
    assert_int_equal(sulfur_nurbs_curve_evaluate_many_f64(&curve, parameters, 5, NULL, result), SULFUR_STATUS_SUCCESS);
    for (unsigned i = 0; i < 5; ++i) {
        assert_true(fabs(sulfur_vec3d_length(result[i].position) - 1) < 2e-14);
        assert_true(fabs(sulfur_vec3d_dot(result[i].position, result[i].derivative)) < 2e-14);
    }
    assert_true(fabs(result[2].position.x - weights[1]) < 1e-14);
    assert_true(fabs(result[2].position.y - weights[1]) < 1e-14);
    assert_true(result[4].position.x == 0 && result[4].position.y == 1);
    const double scaled[] = {1e180, .7071067811865475244e180, 1e180};
    curve.weights = scaled;
    assert_int_equal(sulfur_nurbs_curve_evaluate_f64(&curve, .5, &value), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(value.position.x - result[2].position.x) < 1e-14);
    assert_true(fabs(value.derivative.y - result[2].derivative.y) < 1e-14);
    const sulfur_nurbs_tessellation tess = {.u_subdivisions = 12};
    sulfur_primitive_mesh *mesh;
    assert_int_equal(sulfur_nurbs_curve_tessellate(&curve, &tess, &mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(mesh->geometry.index_count, 24);
    assert_int_equal(mesh->sections[0].topology, SULFUR_MESH_LINES);
    sulfur_primitive_mesh_destroy(mesh);

    const double discontinuous[] = {0,0,.3,.3,1,1};
    const sulfur_vec3d step[] = {{0,0,0},{1,0,0},{3,1,0},{5,1,0}};
    curve = (sulfur_nurbs_curve){.axis = {discontinuous,4,2,6}, .control_points = step};
    assert_int_equal(sulfur_nurbs_curve_evaluate_f64(&curve, .3, &value), SULFUR_STATUS_SUCCESS);
    assert_true(value.position.x == 3 && value.position.y == 1);
    sulfur_nurbs_parameter *samples;
    uint32_t count;
    assert_int_equal(sulfur_nurbs_axis_sample(&curve.axis, 4, NULL, &samples, &count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 7);
    assert_true(samples[2].value < .3 && samples[3].value == .3 && samples[3].break_before);
    free(samples);
}

static void test_nurbs_surfaces(void **state)
{
    (void)state;
    const double knots[] = {0,0,1,1};
    const sulfur_nurbs_axis axis = {knots, 2, 2, 4};
    const sulfur_vec3d points[] = {{0,0,0},{4,0,0},{0,2,0},{4,2,0}};
    sulfur_nurbs_surface surface = {.u = axis, .v = axis, .control_points = points};
    sulfur_nurbs_surface_result result;
    assert_int_equal(sulfur_nurbs_surface_evaluate_f64(&surface, (sulfur_vec2d){.25,.75}, &result), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(result.position.x - 1) < 1e-14 && fabs(result.position.y - 1.5) < 1e-14);
    assert_true(fabs(result.du.x - 4) < 1e-14 && fabs(result.dv.y - 2) < 1e-14);
    assert_true(result.normal_defined && result.normal.z == 1);
    const sulfur_vec3d texture_points[] = {{.25,0,0},{.75,0,0},{.25,2,0},{.75,2,0}};
    const sulfur_nurbs_surface texture = {.u = axis, .v = axis, .control_points = texture_points};
    sulfur_nurbs_tessellation settings = {.u_subdivisions = 2, .v_subdivisions = 3, .texture = &texture};
    sulfur_primitive_mesh *mesh;
    assert_int_equal(sulfur_nurbs_surface_tessellate(&surface, &settings, &mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(mesh->section_count, 1);
    assert_int_equal(mesh->geometry.index_count, 36);
    assert_true(mesh->texcoords[0].x == .25f && mesh->texcoords[11].y == 2.f);
    sulfur_primitive_mesh_destroy(mesh);
    settings.limits.max_work = 10;
    assert_int_equal(sulfur_nurbs_surface_tessellate(&surface, &settings, &mesh), SULFUR_STATUS_INVALID_RANGE);
    assert_null(mesh);

    const sulfur_vec3d singular[] = {{0,0,0},{0,0,0},{0,2,0},{4,2,0}};
    surface.control_points = singular;
    assert_int_equal(sulfur_nurbs_surface_evaluate_f64(&surface, (sulfur_vec2d){.25,0}, &result), SULFUR_STATUS_SUCCESS);
    assert_false(result.normal_defined);
    assert_true(result.normal.z == 0);

    double uniform[16];
    assert_int_equal(sulfur_nurbs_knots_f64(9, 7, false, uniform), SULFUR_STATUS_SUCCESS);
    const sulfur_nurbs_axis high_order = {uniform,9,7,16};
    sulfur_vec2d domain;
    assert_int_equal(sulfur_nurbs_axis_domain(&high_order, &domain), SULFUR_STATUS_SUCCESS);
    assert_true(domain.x == 0 && domain.y == 1);
    uniform[7] = -2;
    assert_int_equal(sulfur_nurbs_axis_domain(&high_order, &domain), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_nurbs_trimming_and_boundaries(void **state)
{
    (void)state;
    const double knots[] = {0,0,1,1};
    const sulfur_nurbs_axis axis = {knots,2,2,4};
    const sulfur_vec3d controls[] = {{-1,-1,0},{1,-1,0},{-1,1,0},{1,1,0}};
    const sulfur_nurbs_surface surface = {.u = axis, .v = axis, .control_points = controls};
    const sulfur_vec3d neighbor_points[] = {{1,-1,0},{3,-1,1},{1,1,0},{3,1,1}};
    const sulfur_nurbs_surface neighbor = {.u = axis, .v = axis, .control_points = neighbor_points};
    assert_true(sulfur_nurbs_boundaries_match(&surface,SULFUR_NURBS_MAX_U,&neighbor,SULFUR_NURBS_MIN_U));
    assert_false(sulfur_nurbs_boundaries_match(&surface,SULFUR_NURBS_MAX_U,&neighbor,SULFUR_NURBS_MAX_U));

    sulfur_nurbs_subdivision_plan *plan;
    assert_int_equal(sulfur_nurbs_subdivision_plan_create(3, &plan), SULFUR_STATUS_SUCCESS);
    const sulfur_nurbs_patch_subdivisions patches[] = {{&surface, 0, 3, 4}, {&neighbor, 1, 2, 8}};
    assert_int_equal(sulfur_nurbs_subdivision_plan_connect(plan, patches, 2, NULL, NULL), SULFUR_STATUS_SUCCESS);
    const sulfur_nurbs_patch_subdivisions later[] = {{&neighbor, 1, 2, 12}};
    assert_int_equal(sulfur_nurbs_subdivision_plan_connect(plan, later, 1, NULL, NULL), SULFUR_STATUS_SUCCESS);
    uint32_t subdivisions[2];
    assert_int_equal(sulfur_nurbs_subdivision_plan_get(plan, 0, subdivisions), SULFUR_STATUS_SUCCESS);
    assert_int_equal(subdivisions[0], 3);
    assert_int_equal(subdivisions[1], 12);
    assert_int_equal(sulfur_nurbs_subdivision_plan_get(plan, 2, subdivisions), SULFUR_STATUS_SUCCESS);
    assert_int_equal(subdivisions[0] + subdivisions[1], 0);
    sulfur_nurbs_subdivision_plan_destroy(plan);

    sulfur_vec2d outside[] = {{0,0},{1,0},{1,1},{0,1}};
    sulfur_vec2d inside[] = {{.25,.25},{.25,.75},{.75,.75},{.75,.25}};
    const sulfur_contour_f64 loops[] = {{outside,4,true},{inside,4,true}};
    const sulfur_nurbs_tessellation opts = {.u_subdivisions = 7, .v_subdivisions = 9};
    sulfur_primitive_mesh *mesh;
    assert_int_equal(sulfur_nurbs_trimmed_surface_tessellate(&surface,&opts,loops,2,&mesh),SULFUR_STATUS_SUCCESS);
    assert_non_null(mesh);
    assert_true(mesh->geometry.vertex_count < mesh->geometry.index_count);
    double area = 0;
    for (uint32_t i = 0; i < mesh->geometry.index_count; i += 3) {
        const sulfur_vec3f a = mesh->positions[mesh->indices[i]], b = mesh->positions[mesh->indices[i+1]],
            c = mesh->positions[mesh->indices[i+2]];
        const double x = (a.x+b.x+c.x)/3, y = (a.y+b.y+c.y)/3;
        assert_true(fabs(x) >= .499 || fabs(y) >= .499);
        area += ((double)(b.x-a.x)*(c.y-a.y)-(double)(c.x-a.x)*(b.y-a.y))*.5;
    }
    assert_true(fabs(area-3) < 1e-6);
    sulfur_primitive_mesh_destroy(mesh);
    inside[1] = (sulfur_vec2d){.75,.25};
    inside[3] = (sulfur_vec2d){.25,.75};
    assert_int_equal(sulfur_nurbs_trimmed_surface_tessellate(&surface,&opts,loops,2,&mesh),SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(mesh);
}

static void test_nurbs_contour_assembly(void **state)
{
    (void)state;
    const double knots[] = {0,0,1,1};
    const sulfur_nurbs_curve curve = {.axis = {knots,2,2,4},
        .control_points = (sulfur_vec3d[]){{0,0,0},{1,0,0}}};
    sulfur_vec3d *points;
    uint32_t count;
    const sulfur_nurbs_limits limits = {.max_samples = 8};
    assert_int_equal(sulfur_nurbs_curve_polyline_f64(&curve,2,1e-12,&limits,&points,&count),SULFUR_STATUS_SUCCESS);
    assert_int_equal(count,3);
    assert_true(points[1].x == .5);
    sulfur_contour_f64 contour = {0};
    assert_int_equal(sulfur_contour_append_planar_f64(&contour,points,count,5,1e-12),SULFUR_STATUS_SUCCESS);
    free(points);
    const sulfur_vec3d disconnected[] = {{2,0,0},{0,0,0}};
    assert_int_equal(sulfur_contour_append_planar_f64(&contour,disconnected,2,5,1e-12),SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(contour.count,3);
    const sulfur_vec3d rest[] = {{1,0,0},{1,1,0},{0,0,0}};
    assert_int_equal(sulfur_contour_append_planar_f64(&contour,rest,3,4,1e-12),SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_contour_append_planar_f64(&contour,rest,3,5,1e-12),SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_contour_close_f64(&contour,1e-12));
    assert_int_equal(contour.count,4);
    assert_true(sulfur_contour_close_f64(&contour,1e-12));
    assert_int_equal(contour.count,4);
    free(contour.points);
}

static void test_planar_generation(void **state)
{
    (void)state;
    sulfur_vec3f positions[4];
    sulfur_vec2f uv[6];
    uint32_t count;
    assert_int_equal(sulfur_geometry_circle_arc_xy_f32(2, 0, SULFUR_MATH_PI_F64 / 2, 2,
        true, positions, uv, 4, &count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 4);
    assert_float_equal(positions[2].y, 2, .00001f);
    assert_float_equal(uv[2].y, 1, 0);
    assert_float_equal(uv[3].x, .5f, 0);
    assert_int_equal(sulfur_geometry_circle_arc_xy_f32(2, 0, 2 * SULFUR_MATH_PI_F64, 4,
        false, positions, NULL, 3, &count), SULFUR_STATUS_INVALID_RANGE);
    const sulfur_vec3f triangles[] = {{0,0,0}, {0,1,0}, {2,0,0}, {0,0,0}, {1,1,0}, {2,2,0}};
    uint32_t indices[6];
    assert_int_equal(sulfur_geometry_planar_triangles_xy_f32(triangles, 6, uv, indices, &count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 3);
    assert_int_equal(indices[1], 2);
    assert_int_equal(indices[2], 1);
    assert_float_equal(uv[1].y, .5f, 0);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_basic_primitives),
        cmocka_unit_test(test_planar_generation),
        cmocka_unit_test(test_other_primitives),
        cmocka_unit_test(test_elevation_primitive), cmocka_unit_test(test_elevation_frame),
        cmocka_unit_test(test_nurbs_curves), cmocka_unit_test(test_nurbs_surfaces), cmocka_unit_test(test_nurbs_trimming_and_boundaries), cmocka_unit_test(test_nurbs_contour_assembly),
        cmocka_unit_test(test_extrusion_primitive), cmocka_unit_test(test_extrusion_frames_and_seams),
        cmocka_unit_test(test_extrusion_concave_cap),
        cmocka_unit_test(test_extrusion_cap_policies), cmocka_unit_test(test_extrusion_coordinate_precision),
        cmocka_unit_test(test_oriented_tangents_and_invalid_inputs),
#ifdef __linux__
        cmocka_unit_test(test_primitive_allocation_failures),
#endif
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
