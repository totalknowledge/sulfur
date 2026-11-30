#include <sulfur/math/arithmetic.h>
#include <sulfur/scene.h>

#include <float.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <math.h>
#include <stdlib.h>
#include <cmocka.h>

static sulfur_status motion(double time, sulfur_mat4d *matrix, void *user)
{
    (void)user;
    *matrix = sulfur_transform_translation_f64((sulfur_vec3d){0, time, 0});
    return SULFUR_STATUS_SUCCESS;
}

static void test_native_scene(void **state)
{
    (void)state;
    sulfur_scene *scene = NULL;
    const sulfur_coordinate_system cylindrical = {.kind = SULFUR_COORDINATE_CYLINDRICAL};
    assert_int_equal(sulfur_scene_create(&cylindrical, &scene), SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_material materials[2] = {0};
    const sulfur_mesh_section section = {.topology = SULFUR_MESH_TRIANGLES, .index_count = 3, .material = 0};
    const sulfur_scene_mesh mesh = {.geometry = {.materials = materials, .material_count = 2,
        .sections = &section, .section_count = 1}};
    uint32_t mesh_id, camera_id, light_id, root_id, child_id, independent;
    assert_int_equal(sulfur_scene_add_mesh(scene, &mesh, &mesh_id), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_camera(scene, &(sulfur_scene_camera){.name = "camera"}, &camera_id), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_light(scene, &(sulfur_scene_light){.name = "light"}, &light_id), SULFUR_STATUS_SUCCESS);
    sulfur_scene_node root = sulfur_scene_node_default();
    root.placement = (sulfur_scene_placement){.enabled = true, .position = {2, SULFUR_MATH_PI_F64 / 2, 1}};
    root.camera = camera_id;
    root.light = light_id;
    assert_int_equal(sulfur_scene_add_node(scene, &root, &root_id), SULFUR_STATUS_SUCCESS);
    sulfur_scene_node definition = sulfur_scene_node_default();
    definition.mesh = mesh_id;
    definition.local = sulfur_transform_translation_f32((sulfur_vec3f){1, 0, 0});
    assert_int_equal(sulfur_scene_add_occurrence(scene, &definition, root_id, &child_id), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_occurrence(scene, &definition, UINT32_MAX, &independent), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_scene_get_asset(scene);
    assert_ptr_equal(asset->nodes[child_id].definition, &definition);
    assert_ptr_equal(asset->nodes[independent].definition, &definition);
    assert_int_equal(sulfur_scene_add_node(scene, &root, &root_id), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_scene_instance *first = NULL, *second = NULL;
    assert_int_equal(sulfur_scene_instance_create(asset, &first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset, &second), SULFUR_STATUS_SUCCESS);
    sulfur_mat4d world;
    assert_int_equal(sulfur_scene_instance_get_world_f64(first, child_id, &world, NULL), SULFUR_STATUS_SUCCESS);
    assert_true(fabs(world.m[3] - 1) < 1e-14 && world.m[7] == 2 && world.m[11] == 1);
    uint64_t revision = sulfur_scene_instance_revision(first);
    assert_int_equal(sulfur_scene_instance_update(first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_updated_nodes(first), 0);
    assert_int_equal(sulfur_scene_instance_revision(first), revision);
    assert_int_equal(sulfur_scene_instance_set_material(first, child_id, 0, 1), SULFUR_STATUS_SUCCESS);
    uint32_t material;
    assert_int_equal(sulfur_scene_instance_get_material(first, child_id, 0, &material), SULFUR_STATUS_SUCCESS);
    assert_int_equal(material, 1);
    assert_int_equal(sulfur_scene_instance_get_material(second, child_id, 0, &material), SULFUR_STATUS_SUCCESS);
    assert_int_equal(material, 0);
    assert_int_equal(sulfur_scene_instance_set_visible(first, root_id, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_updated_nodes(first), 2);
    bool visible;
    assert_int_equal(sulfur_scene_instance_get_visible(first, child_id, &visible), SULFUR_STATUS_SUCCESS);
    assert_false(visible);
    assert_int_equal(sulfur_scene_instance_get_visible(second, child_id, &visible), SULFUR_STATUS_SUCCESS);
    assert_true(visible);
    assert_int_equal(sulfur_scene_instance_set_parent(first, root_id, child_id), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_instance_set_parent(first, child_id, UINT32_MAX), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_updated_nodes(first), 1);
    assert_int_equal(sulfur_scene_instance_get_visible(first, child_id, &visible), SULFUR_STATUS_SUCCESS);
    assert_true(visible);
    assert_int_equal(sulfur_scene_instance_get_world_f64(first, child_id, &world, NULL), SULFUR_STATUS_SUCCESS);
    assert_true(world.m[7] == 0);
    sulfur_scene_instance_destroy(first);
    sulfur_scene_instance_destroy(second);
    sulfur_scene_destroy(scene);
}

static void test_frames_and_precision(void **state)
{
    (void)state;
    sulfur_reference_frame moving = {.origin = {1e12, 0, 0}, .orientation = {0,0,0,1}, .units = 1, .motion = motion};
    sulfur_scene_node nodes[] = {sulfur_scene_node_default(), sulfur_scene_node_default(), sulfur_scene_node_default()};
    nodes[0].placement = (sulfur_scene_placement){.enabled = true, .position = {.125, .25, 0}, .frame = &moving};
    nodes[1].parent = 0;
    const sulfur_scene_asset asset = {.nodes = nodes, .node_count = 3};
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(&asset, &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_local_f64(instance, 1,
        sulfur_transform_translation_f64((sulfur_vec3d){.0009765625, .25, 0})), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update_at(instance, 4), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_updated_nodes(instance), 2);
    sulfur_mat4f render;
    assert_int_equal(sulfur_scene_instance_get_render_transform(instance, 1, (sulfur_vec3d){1e12, 0, 0}, &render),
        SULFUR_STATUS_SUCCESS);
    assert_float_equal(render.m[3], .1259765625f, FLT_EPSILON);
    assert_float_equal(render.m[7], 4.5f, FLT_EPSILON);
    assert_int_equal(sulfur_scene_instance_update_at(instance, 4), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_updated_nodes(instance), 0);
    moving.origin.x += 8;
    ++moving.revision;
    assert_int_equal(sulfur_scene_instance_update_at(instance, 4), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_updated_nodes(instance), 2);
    sulfur_scene_placement native;
    assert_int_equal(sulfur_scene_instance_get_placement(instance, 0, &native), SULFUR_STATUS_SUCCESS);
    assert_true(native.position.x == .125);
    moving.parent = &moving;
    assert_int_equal(sulfur_scene_instance_update_at(instance, 5), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_scene_instance_destroy(instance);

    nodes[0].parent = 1;
    assert_int_equal(sulfur_scene_instance_create(&asset, &instance), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(instance);
}

#ifdef __linux__
static unsigned remaining;
static bool failing;
void *__real_calloc(size_t count, size_t size);
void *__wrap_calloc(size_t count, size_t size)
{
    if (failing && remaining-- == 0U) {
        failing = false;
        return NULL;
    }
    return __real_calloc(count, size);
}

static void test_allocation_failure(void **state)
{
    (void)state;
    sulfur_scene_node node = sulfur_scene_node_default();
    node.placement.enabled = true;
    const sulfur_scene_asset asset = {.nodes = &node, .node_count = 1};
    for (unsigned i = 0U; i < 12U; ++i) {
        sulfur_scene_instance *instance = NULL;
        remaining = i;
        failing = true;
        const sulfur_status status = sulfur_scene_instance_create(&asset, &instance);
        failing = false;
        if (status == SULFUR_STATUS_SUCCESS) {
            assert_true(i >= 6U);
            sulfur_scene_instance_destroy(instance);
            return;
        }
        assert_int_equal(status, SULFUR_STATUS_ALLOCATION_FAILED);
        assert_null(instance);
    }
    fail();
}
#endif

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_native_scene), cmocka_unit_test(test_frames_and_precision),
#ifdef __linux__
        cmocka_unit_test(test_allocation_failure),
#endif
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
