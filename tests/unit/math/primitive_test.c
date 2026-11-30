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
    sulfur_primitive_box_desc box = {2,4,6,2,3,4,SULFUR_BOX_ALL_FACES};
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
    const sulfur_primitive_frustum_desc frustum = {0.f,1.f,2.f,16,2,SULFUR_REVOLVED_SIDE|SULFUR_REVOLVED_TOP};
    assert_int_equal(sulfur_primitive_frustum(&frustum,NULL,&mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 2U);
    assert_float_equal(mesh->normals[0].y,-.4472136f,.00001f);
    sulfur_primitive_mesh_destroy(mesh);
}

static void test_other_primitives(void **state)
{
    (void)state;
    sulfur_primitive_mesh *mesh = NULL;
    sulfur_primitive_plane_desc plane = {4,2,3,2,{0,1,0},{0,0,-1},true};
    assert_int_equal(sulfur_primitive_plane(&plane,NULL,&mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 2U);
    assert_float_equal(mesh->normals[0].y,1.f,.00001f);
    assert_float_equal(mesh->normals[12].y,-1.f,.00001f);
    sulfur_primitive_mesh_destroy(mesh);
    plane.up = plane.normal;
    assert_int_equal(sulfur_primitive_plane(&plane,NULL,&mesh), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(mesh);
    sulfur_primitive_disk_desc disk = {1,2,2,16,0.,1.5707963267948966};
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
    sulfur_primitive_elevation_desc desc = {.samples=heights,.sample_count=6,.columns=3,.rows=2,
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

static void test_oriented_tangents_and_invalid_inputs(void **state)
{
    (void)state;
    const sulfur_primitive_options tangent_options = {.tangents = true};
    sulfur_primitive_plane_desc plane = {4.f, 2.f, 2U, 1U, {0, 1, 0}, {0, 0, -1}, true};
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

    const sulfur_primitive_box_desc box = {1.f, 1.f, 1.f, 65535U, 65535U, 65535U, SULFUR_BOX_ALL_FACES};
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
    const sulfur_primitive_elevation_desc grid = {.samples = samples, .sample_count = 4U, .columns = 2U, .rows = 2U,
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

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_basic_primitives),
        cmocka_unit_test(test_other_primitives),
        cmocka_unit_test(test_elevation_primitive),
        cmocka_unit_test(test_oriented_tangents_and_invalid_inputs),
#ifdef __linux__
        cmocka_unit_test(test_primitive_allocation_failures),
#endif
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
