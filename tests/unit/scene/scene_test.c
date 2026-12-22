#include <sulfur/math/arithmetic.h>
#include <sulfur/math/transform.h>
#include <sulfur/scene.h>

#include <float.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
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
    const sulfur_scene_node *owned = sulfur_scene_get_definition(scene, 1U);
    assert_non_null(owned);
    assert_int_equal(sulfur_scene_add_occurrence(scene, owned, UINT32_MAX, &independent), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_scene_get_asset(scene);
    assert_ptr_not_equal(owned, &definition);
    assert_ptr_equal(asset->nodes[child_id].definition, owned);
    assert_ptr_equal(asset->nodes[independent].definition, owned);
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

static void test_definition_ownership(void **state)
{
    (void)state;
    sulfur_scene *scene = NULL;
    assert_int_equal(sulfur_scene_create(NULL, &scene), SULFUR_STATUS_SUCCESS);
    uint32_t definition;
    {
        char name[] = "shared";
        uint32_t materials[] = {3U, 5U};
        sulfur_scene_node node = sulfur_scene_node_default();
        node.name = name;
        node.materials = materials;
        node.material_count = 2U;
        assert_int_equal(sulfur_scene_add_definition(scene, &node, &definition), SULFUR_STATUS_SUCCESS);
        name[0] = 'x';
        materials[0] = 9U;
    }
    const sulfur_scene_node *owned = sulfur_scene_get_definition(scene, definition);
    assert_non_null(owned);
    for (uint32_t i = 0; i < 40U; ++i) {
        uint32_t unused;
        assert_int_equal(sulfur_scene_add_definition(scene, owned, &unused), SULFUR_STATUS_SUCCESS);
    }
    assert_ptr_equal(sulfur_scene_get_definition(scene, definition), owned);
    assert_string_equal(owned->name, "shared");
    assert_int_equal(owned->materials[0], 3U);
    for (uint32_t i = 0; i < 19U; ++i) {
        uint32_t occurrence;
        assert_int_equal(sulfur_scene_instantiate(scene, definition, UINT32_MAX, &occurrence), SULFUR_STATUS_SUCCESS);
        assert_int_equal(occurrence, i);
    }
    const sulfur_scene_asset *asset = sulfur_scene_get_asset(scene);
    sulfur_scene_instance *first, *second;
    assert_int_equal(sulfur_scene_instance_create(asset, &first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset, &second), SULFUR_STATUS_SUCCESS);
    sulfur_scene_destroy(scene);
    sulfur_scene_instance_destroy(first);
    uint32_t resolved;
    assert_int_equal(sulfur_scene_get_occurrence_definition(sulfur_scene_instance_get_asset(second), 18U, &resolved),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(resolved, definition);
    assert_ptr_equal(asset->nodes[18].definition, owned);
    assert_string_equal(owned->name, "shared");
    sulfur_scene_instance_destroy(second);
}

static void test_shared_hierarchy(void **state)
{
    (void)state;
    sulfur_scene *scene = NULL;
    assert_int_equal(sulfur_scene_create(NULL, &scene), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_set_limits(scene, &(sulfur_scene_limits){3U, 13U}), SULFUR_STATUS_SUCCESS);
    uint32_t assembly, branch, leaf;
    sulfur_scene_node node = sulfur_scene_node_default();
    assert_int_equal(sulfur_scene_add_definition(scene, &node, &assembly), SULFUR_STATUS_SUCCESS);
    node.local = sulfur_transform_translation_f32((sulfur_vec3f){0, 2, 0});
    assert_int_equal(sulfur_scene_add_definition(scene, &node, &branch), SULFUR_STATUS_SUCCESS);
    node.local = sulfur_transform_translation_f32((sulfur_vec3f){0, 0, 3});
    assert_int_equal(sulfur_scene_add_definition(scene, &node, &leaf), SULFUR_STATUS_SUCCESS);
    uint32_t root_a, root_b, root_c;
    assert_int_equal(sulfur_scene_instantiate(scene, assembly, UINT32_MAX, &root_a), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene, assembly, UINT32_MAX, &root_b), SULFUR_STATUS_SUCCESS);
    uint32_t edge, first_edge, second_edge;
    assert_int_equal(sulfur_scene_add_definition_child(scene, branch, leaf, &edge), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_definition_child(scene, assembly, branch, &first_edge), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_definition_child(scene, assembly, branch, &second_edge), SULFUR_STATUS_SUCCESS);
    assert_int_not_equal(first_edge, second_edge);
    assert_int_equal(sulfur_scene_add_definition_child(scene, leaf, assembly, &edge), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_add_definition_child(scene, leaf, leaf, &edge), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_add_definition_child(scene, assembly, branch, &edge), SULFUR_STATUS_INVALID_RANGE);
    uint32_t child_slots;
    const uint32_t *children = sulfur_scene_get_definition_children(scene, assembly, &child_slots);
    assert_int_equal(child_slots, 2U);
    assert_int_equal(children[first_edge], branch);
    assert_int_equal(children[second_edge], branch);
    assert_int_equal(sulfur_scene_instantiate(scene, assembly, root_b, &root_c), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_scene_remove_definition(scene, branch), SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(sulfur_scene_remove_definition_child(scene, assembly, first_edge), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_remove_occurrence(scene, root_a), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_remove_occurrence(scene, root_a), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_instantiate(scene, leaf, root_a, &root_c), SULFUR_STATUS_INVALID_ARGUMENT);
    uint32_t obsolete, replacement;
    assert_int_equal(sulfur_scene_add_definition(scene, &node, &obsolete), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_remove_definition(scene, obsolete), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_definition(scene, &node, &replacement), SULFUR_STATUS_SUCCESS);
    assert_int_not_equal(obsolete, replacement);
    assert_null(sulfur_scene_get_definition(scene, obsolete));
    assert_int_equal(sulfur_scene_instantiate(scene, obsolete, UINT32_MAX, &root_c), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_instantiate(scene, assembly, UINT32_MAX, &root_c), SULFUR_STATUS_SUCCESS);
    assert_int_equal(root_c, 10U);
    assert_int_equal(sulfur_scene_instantiate(scene, leaf, UINT32_MAX, &edge), SULFUR_STATUS_INVALID_RANGE);
    const sulfur_scene_asset *asset = sulfur_scene_get_asset(scene);
    assert_int_equal(asset->node_count, 13U);
    assert_false(sulfur_scene_occurrence_exists(asset, root_a));
    assert_false(sulfur_scene_occurrence_exists(asset, 2U));
    const uint32_t branch_b = sulfur_scene_next_child(asset, root_b, UINT32_MAX);
    const uint32_t branch_c = sulfur_scene_next_child(asset, root_c, UINT32_MAX);
    const uint32_t leaf_b = sulfur_scene_next_child(asset, branch_b, UINT32_MAX);
    const uint32_t leaf_c = sulfur_scene_next_child(asset, branch_c, UINT32_MAX);
    assert_int_equal(branch_b, 6U);
    assert_int_equal(leaf_b, 7U);
    assert_int_equal(leaf_c, 12U);
    assert_int_equal(sulfur_scene_next_child(asset, root_b, branch_b), UINT32_MAX);
    assert_int_equal(sulfur_scene_next_occurrence(asset, leaf, UINT32_MAX), leaf_c);
    assert_int_equal(sulfur_scene_next_occurrence(asset, leaf, leaf_c), leaf_b);
    assert_int_equal(sulfur_scene_next_occurrence(asset, leaf, leaf_b), UINT32_MAX);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(asset, &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance, root_a, NULL, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_instance_set_local(instance, root_b,
        sulfur_transform_translation_f32((sulfur_vec3f){4, 0, 0})), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_updated_nodes(instance), 3U);
    sulfur_mat4d world;
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance, leaf_b, &world, NULL), SULFUR_STATUS_SUCCESS);
    assert_true(world.m[3] == 4 && world.m[7] == 2 && world.m[11] == 3);
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance, leaf_c, &world, NULL), SULFUR_STATUS_SUCCESS);
    assert_true(world.m[3] == 0 && world.m[7] == 2 && world.m[11] == 3);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);
}

static void test_definition_state(void **state)
{
    (void)state;
    sulfur_scene *scene = NULL;
    assert_int_equal(sulfur_scene_create(NULL, &scene), SULFUR_STATUS_SUCCESS);
    sulfur_scene_node node = sulfur_scene_node_default();
    uint32_t definition, a, b, unrelated;
    assert_int_equal(sulfur_scene_add_definition(scene, &node, &definition), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene, definition, UINT32_MAX, &a), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene, definition, UINT32_MAX, &b), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_node(scene, &node, &unrelated), SULFUR_STATUS_SUCCESS);
    const sulfur_mat4f authored = sulfur_transform_translation_f32((sulfur_vec3f){0, 0, 2});
    node.local = authored;
    assert_int_equal(sulfur_scene_set_definition(scene, definition, &node), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_scene_get_asset(scene);
    sulfur_scene_instance *left, *right;
    assert_int_equal(sulfur_scene_instance_create(asset, &left), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset, &right), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_local(left, a, authored), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_visible(left, a, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_definition_local(left, definition,
        sulfur_transform_translation_f32((sulfur_vec3f){4, 0, 5})), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_definition_visible(left, definition, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(left), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_updated_nodes(left), 1U);
    sulfur_mat4d world;
    assert_int_equal(sulfur_scene_instance_get_world_f64(left, a, &world, NULL), SULFUR_STATUS_SUCCESS);
    assert_true(world.m[3] == 0 && world.m[11] == 2);
    assert_int_equal(sulfur_scene_instance_get_world_f64(left, b, &world, NULL), SULFUR_STATUS_SUCCESS);
    assert_true(world.m[3] == 4 && world.m[11] == 5);
    assert_int_equal(sulfur_scene_instance_get_world_f64(right, b, &world, NULL), SULFUR_STATUS_SUCCESS);
    assert_true(world.m[3] == 0 && world.m[11] == 2);
    bool visible;
    assert_int_equal(sulfur_scene_instance_get_visible(left, a, &visible), SULFUR_STATUS_SUCCESS);
    assert_true(visible);
    assert_int_equal(sulfur_scene_instance_get_visible(left, b, &visible), SULFUR_STATUS_SUCCESS);
    assert_false(visible);
    assert_int_equal(sulfur_scene_instance_get_visible(right, b, &visible), SULFUR_STATUS_SUCCESS);
    assert_true(visible);

    const sulfur_coordinate_system cylindrical = {.kind = SULFUR_COORDINATE_CYLINDRICAL};
    const sulfur_scene_placement cartesian = {.enabled = true, .position = {3, 0, 0}};
    const sulfur_scene_placement native = {.enabled = true, .coordinates = &cylindrical,
        .position = {2, SULFUR_MATH_PI_F64 / 2, 1}};
    assert_int_equal(sulfur_scene_instance_set_placement(left, a, &cartesian), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_definition_placement(left, definition, &native), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_definition_local_f64(left, definition,
        sulfur_transform_translation_f64((sulfur_vec3d){1e12 + .25, 0, 5})), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(left), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_world_f64(left, a, &world, NULL), SULFUR_STATUS_SUCCESS);
    assert_true(world.m[3] == 3 && world.m[11] == 2);
    assert_int_equal(sulfur_scene_instance_get_world_f64(left, b, &world, NULL), SULFUR_STATUS_SUCCESS);
    assert_true(world.m[3] == 1e12 + .25 && world.m[7] == 2 && world.m[11] == 6);
    sulfur_mat4f relative;
    assert_int_equal(sulfur_scene_instance_get_render_transform(left, b, (sulfur_vec3d){1e12, 0, 0}, &relative),
        SULFUR_STATUS_SUCCESS);
    assert_float_equal(relative.m[3], .25f, 0.f);
    assert_int_equal(sulfur_scene_instance_update(left), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_updated_nodes(left), 0U);
    sulfur_scene_instance_reset(left);
    assert_int_equal(sulfur_scene_instance_update(left), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_world_f64(left, b, &world, NULL), SULFUR_STATUS_SUCCESS);
    assert_true(world.m[3] == 0 && world.m[11] == 2);
    sulfur_scene_instance_destroy(right);
    sulfur_scene_instance_destroy(left);
    sulfur_scene_destroy(scene);
}

static void test_definition_copy(void **state)
{
    (void)state;
    sulfur_scene *scene = NULL;
    assert_int_equal(sulfur_scene_create(NULL, &scene), SULFUR_STATUS_SUCCESS);
    sulfur_scene_node node = sulfur_scene_node_default();
    uint32_t root, part, copy, edge;
    assert_int_equal(sulfur_scene_add_definition(scene, &node, &root), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_definition(scene, &node, &part), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_definition_child(scene, root, part, &edge), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_definition_child(scene, root, part, &edge), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_copy_definition(scene, root, true, &copy), SULFUR_STATUS_SUCCESS);
    uint32_t slots;
    const uint32_t *children = sulfur_scene_get_definition_children(scene, copy, &slots);
    assert_int_equal(slots, 2U);
    assert_int_equal(children[0], children[1]);
    assert_int_not_equal(children[0], part);
    node.local = sulfur_transform_translation_f32((sulfur_vec3f){0, 0, 7});
    assert_int_equal(sulfur_scene_set_definition(scene, children[0], &node), SULFUR_STATUS_SUCCESS);
    assert_float_equal(sulfur_scene_get_definition(scene, part)->local.m[11], 0.f, 0.f);
    assert_float_equal(sulfur_scene_get_definition(scene, children[1])->local.m[11], 7.f, 0.f);
    sulfur_scene_destroy(scene);
}

static void test_definition_resources(void **state)
{
    (void)state;
    sulfur_scene *scene = NULL;
    assert_int_equal(sulfur_scene_create(NULL, &scene), SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_section sections[] = {{.material = 0U}, {.material = 1U}};
    const sulfur_scene_morph morph = {.default_weight = .25f, .min_weight = 0.f, .max_weight = 1.f};
    sulfur_scene_mesh mesh = {.geometry = {.sections = sections, .section_count = 1U, .material_count = 2U,
        .bounds.box = {{-1, -1, -1}, {1, 1, 1}}}};
    uint32_t initial_mesh, replacement;
    assert_int_equal(sulfur_scene_add_mesh(scene, &mesh, &initial_mesh), SULFUR_STATUS_SUCCESS);
    mesh.geometry.section_count = 2U;
    mesh.geometry.bounds.box.max = (sulfur_vec3f){2, 3, 4};
    mesh.morphs = &morph;
    mesh.morph_count = 1U;
    assert_int_equal(sulfur_scene_add_mesh(scene, &mesh, &replacement), SULFUR_STATUS_SUCCESS);
    sulfur_scene_node node = sulfur_scene_node_default();
    node.mesh = initial_mesh;
    uint32_t definition, a, b, separate;
    assert_int_equal(sulfur_scene_add_definition(scene, &node, &definition), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene, definition, UINT32_MAX, &a), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene, definition, UINT32_MAX, &b), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_node(scene, &node, &separate), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_scene_get_asset(scene);
    sulfur_scene_instance *first, *second;
    assert_int_equal(sulfur_scene_instance_create(asset, &first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset, &second), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(sulfur_scene_node_mesh(first, a), sulfur_scene_node_mesh(second, b));
    assert_int_equal(sulfur_scene_instance_set_material(first, b, 0U, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_material(first, separate, 0U, 1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_definition_material(first, definition, 0U, 1U), SULFUR_STATUS_SUCCESS);
    uint32_t material;
    assert_int_equal(sulfur_scene_instance_get_material(first, a, 0U, &material), SULFUR_STATUS_SUCCESS);
    assert_int_equal(material, 1U);
    assert_int_equal(sulfur_scene_instance_get_material(first, b, 0U, &material), SULFUR_STATUS_SUCCESS);
    assert_int_equal(material, 0U);
    assert_int_equal(sulfur_scene_instance_get_material(second, a, 0U, &material), SULFUR_STATUS_SUCCESS);
    assert_int_equal(material, 0U);
    assert_int_equal(sulfur_scene_instance_set_definition_mesh(first, definition, replacement), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(sulfur_scene_node_mesh(first, a), &asset->meshes[replacement]);
    assert_ptr_equal(sulfur_scene_node_mesh(first, b), &asset->meshes[replacement]);
    assert_ptr_equal(sulfur_scene_node_mesh(second, a), &asset->meshes[initial_mesh]);
    assert_int_equal(sulfur_scene_instance_get_material(first, separate, 0U, &material), SULFUR_STATUS_SUCCESS);
    assert_int_equal(material, 1U);
    assert_int_equal(sulfur_scene_instance_get_material(first, b, 1U, &material), SULFUR_STATUS_SUCCESS);
    assert_int_equal(material, 1U);
    float weight;
    assert_int_equal(sulfur_scene_instance_get_morph(first, b, 0U, &weight), SULFUR_STATUS_SUCCESS);
    assert_float_equal(weight, .25f, 0.f);
    assert_int_equal(sulfur_scene_instance_set_morph(first, b, 0U, 1.f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_morph(first, a, 0U, &weight), SULFUR_STATUS_SUCCESS);
    assert_float_equal(weight, .25f, 0.f);
    assert_int_equal(sulfur_scene_instance_update(first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_updated_nodes(first), 2U);
    sulfur_aabbd bounds;
    assert_int_equal(sulfur_scene_instance_get_bounds(first, a, &bounds), SULFUR_STATUS_SUCCESS);
    assert_true(bounds.max.x == 2 && bounds.max.y == 3 && bounds.max.z == 4);
    sulfur_scene_instance_reset(first);
    assert_int_equal(sulfur_scene_instance_update(first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_material(first, b, 1U, &material), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_instance_get_bounds(first, a, &bounds), SULFUR_STATUS_SUCCESS);
    assert_true(bounds.max.x == 1 && bounds.max.y == 1 && bounds.max.z == 1);
    sulfur_scene_instance_destroy(second);
    sulfur_scene_instance_destroy(first);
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
static unsigned remaining_reserves;
static bool failing_reserve;
void *__real_calloc(size_t count, size_t size);
void *__wrap_calloc(size_t count, size_t size)
{
    if (failing && remaining-- == 0U) {
        failing = false;
        return NULL;
    }
    return __real_calloc(count, size);
}

void *__real_realloc(void *pointer, size_t size);
void *__wrap_realloc(void *pointer, size_t size)
{
    if (failing_reserve && remaining_reserves-- == 0U) {
        failing_reserve = false;
        return NULL;
    }
    return __real_realloc(pointer, size);
}

static void test_failed_expansion(void **state)
{
    (void)state;
    for (unsigned failure = 0U; failure < 3U; ++failure) {
        sulfur_scene *scene = NULL;
        assert_int_equal(sulfur_scene_create(NULL, &scene), SULFUR_STATUS_SUCCESS);
        const sulfur_scene_node node = sulfur_scene_node_default();
        uint32_t root, leaf, edge, occurrence;
        assert_int_equal(sulfur_scene_add_definition(scene, &node, &root), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_scene_add_definition(scene, &node, &leaf), SULFUR_STATUS_SUCCESS);
        for (uint32_t i = 0U; i < 8U; ++i) {
            assert_int_equal(sulfur_scene_instantiate(scene, root, UINT32_MAX, &occurrence), SULFUR_STATUS_SUCCESS);
        }
        remaining_reserves = failure;
        failing_reserve = true;
        const sulfur_status status = sulfur_scene_add_definition_child(scene, root, leaf, &edge);
        failing_reserve = false;
        assert_int_equal(status, SULFUR_STATUS_ALLOCATION_FAILED);
        uint32_t slots;
        sulfur_scene_get_definition_children(scene, root, &slots);
        assert_int_equal(slots, 0U);
        assert_int_equal(sulfur_scene_add_definition_child(scene, root, leaf, &edge), SULFUR_STATUS_SUCCESS);
        const sulfur_scene_asset *asset = sulfur_scene_get_asset(scene);
        assert_int_equal(edge, 0U);
        assert_int_equal(asset->node_count, 16U);
        assert_true(sulfur_scene_next_child(asset, 0U, UINT32_MAX) < asset->node_count);
        sulfur_scene_destroy(scene);
    }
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

static void test_shared_appearance(void **state)
{
    (void)state;
    sulfur_scene *scene;
    assert_int_equal(sulfur_scene_create(NULL, &scene), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_set_unit_meters(scene, .01), SULFUR_STATUS_SUCCESS);
    sulfur_mesh_material material = sulfur_mesh_material_default(SULFUR_SHADING_PBR);
    uint32_t material_id, mesh_id, light_id, light_definition, root, sibling, inside, outside;
    assert_int_equal(sulfur_scene_add_material(scene, &material, NULL, 0U, &material_id), SULFUR_STATUS_SUCCESS);
    uint32_t alternate;
    assert_int_equal(sulfur_scene_add_material(scene, &material, NULL, 0U, &alternate), SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_section section = {.topology = SULFUR_MESH_TRIANGLES, .material = 0U};
    const sulfur_scene_mesh mesh = {.geometry = {.sections = &section, .section_count = 1U,
        .materials = &material, .material_count = 1U}, .shared_materials = &material_id};
    assert_int_equal(sulfur_scene_add_mesh(scene, &mesh, &mesh_id), SULFUR_STATUS_SUCCESS);
    char variant_name[] = "Alternate";
    const sulfur_scene_material_variant_binding binding = {mesh_id, 0, alternate};
    const sulfur_scene_material_variant variant = {variant_name, &binding, 1};
    assert_int_equal(sulfur_scene_set_material_variants(scene, &variant, 1), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_material_variant_binding duplicates[] = {binding, binding};
    const sulfur_scene_material_variant invalid_variant = {"Duplicate", duplicates, 2};
    assert_int_equal(sulfur_scene_set_material_variants(scene, &invalid_variant, 1), SULFUR_STATUS_INVALID_ARGUMENT);
    variant_name[0] = 'X';
    sulfur_scene_light light = sulfur_scene_light_default(SULFUR_LIGHT_SPOT);
    light.scope = SULFUR_SCENE_LIGHT_PARENT_SUBTREE;
    light.profile.attenuation = SULFUR_LIGHT_POLYNOMIAL;
    light.profile.coefficients = (sulfur_vec3f){1.f, 2.f, 3.f};
    light.profile.falloff = SULFUR_SPOT_LINEAR_ANGLE;
    assert_int_equal(sulfur_scene_add_light(scene, &light, &light_id), SULFUR_STATUS_SUCCESS);
    sulfur_scene_light invalid = light;
    invalid.profile.coefficients.y = -1.f;
    assert_int_equal(sulfur_scene_light_validate(&invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = light;
    invalid.shadow.requested = true;
    invalid.shadow.filter_radius = 255U;
    assert_int_equal(sulfur_scene_light_validate(&invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = light;
    invalid.profile.intensity_unit = SULFUR_LIGHT_INTENSITY_LUMEN;
    assert_int_equal(sulfur_scene_light_validate(&invalid), SULFUR_STATUS_UNSUPPORTED);

    sulfur_scene_node node = sulfur_scene_node_default();
    node.mesh = mesh_id;
    assert_int_equal(sulfur_scene_add_node(scene, &node, &root), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_node(scene, &node, &sibling), SULFUR_STATUS_SUCCESS);
    node.mesh = UINT32_MAX;
    node.light = light_id;
    assert_int_equal(sulfur_scene_add_definition(scene, &node, &light_definition), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene, light_definition, root, &inside), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene, light_definition, sibling, &outside), SULFUR_STATUS_SUCCESS);
    const sulfur_environment_source environment_source = {.color = {2,1,1}};
    sulfur_scene_environment environment = sulfur_scene_environment_default(&environment_source);
    assert_int_equal(sulfur_scene_set_environment(scene, &environment), SULFUR_STATUS_SUCCESS);

    const sulfur_scene_asset *asset = sulfur_scene_get_asset(scene);
    assert_int_equal(asset->material_variant_count, 1);
    assert_string_equal(asset->material_variants[0].name, "Alternate");
    sulfur_scene_instance *first, *second;
    assert_int_equal(sulfur_scene_instance_create(asset, &first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset, &second), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_light *resolved_light;
    assert_int_equal(sulfur_scene_instance_get_occurrence_light(first, inside, root, &resolved_light), SULFUR_STATUS_SUCCESS);
    assert_non_null(resolved_light);
    assert_int_equal(sulfur_scene_instance_get_occurrence_light(first, outside, root, &resolved_light), SULFUR_STATUS_SUCCESS);
    assert_null(resolved_light);

    light.intensity = 3.f;
    assert_int_equal(sulfur_scene_instance_set_light(first, light_id, &light), SULFUR_STATUS_SUCCESS);
    light.intensity = 5.f;
    assert_int_equal(sulfur_scene_instance_set_occurrence_light(first, inside, &light), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_occurrence_light(first, inside, root, &resolved_light), SULFUR_STATUS_SUCCESS);
    assert_float_equal(resolved_light->intensity, 5.f, 0.f);
    assert_int_equal(sulfur_scene_instance_get_occurrence_light(first, outside, sibling, &resolved_light), SULFUR_STATUS_SUCCESS);
    assert_float_equal(resolved_light->intensity, 3.f, 0.f);
    assert_int_equal(sulfur_scene_instance_get_occurrence_light(second, inside, root, &resolved_light), SULFUR_STATUS_SUCCESS);
    assert_float_equal(resolved_light->intensity, 1.f, 0.f);

    const sulfur_mesh_material *resolved_material;
    uint32_t shared;
    material.pbr.roughness = .25f;
    assert_int_equal(sulfur_scene_instance_set_shared_material(first, material_id, &material), SULFUR_STATUS_SUCCESS);
    material.pbr.roughness = .5f;
    assert_int_equal(sulfur_scene_instance_set_occurrence_material(first, sibling, 0U, &material), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_resolve_material(first, root, 0U, &shared, &resolved_material), SULFUR_STATUS_SUCCESS);
    assert_int_equal(shared, material_id);
    assert_float_equal(resolved_material->pbr.roughness, .25f, 0.f);
    assert_int_equal(sulfur_scene_instance_resolve_material(first, sibling, 0U, NULL, &resolved_material), SULFUR_STATUS_SUCCESS);
    assert_float_equal(resolved_material->pbr.roughness, .5f, 0.f);
    assert_int_equal(sulfur_scene_instance_resolve_material(second, root, 0U, NULL, &resolved_material), SULFUR_STATUS_SUCCESS);
    assert_float_equal(resolved_material->pbr.roughness, 1.f, 0.f);
    assert_int_equal(sulfur_scene_instance_set_material_variant(first, 0), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_resolve_material(first, root, 0, &shared, &resolved_material), SULFUR_STATUS_SUCCESS);
    assert_int_equal(shared, alternate);
    assert_int_equal(sulfur_scene_instance_resolve_material(first, sibling, 0, NULL, &resolved_material), SULFUR_STATUS_SUCCESS);
    assert_float_equal(resolved_material->pbr.roughness, .5f, 0.f);

    uint32_t definitions[] = {UINT32_MAX, UINT32_MAX, UINT32_MAX};
    assert_int_equal(sulfur_scene_get_occurrence_definition(asset, root, &definitions[0]), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_get_occurrence_definition(asset, sibling, &definitions[1]), SULFUR_STATUS_SUCCESS);
    material.pbr.roughness = .75f;
    uint64_t revision = sulfur_scene_instance_material_revision(first);
    assert_int_equal(sulfur_scene_instance_set_definitions_material(first, definitions, 3, &material), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_instance_material_revision(first), revision);
    assert_int_equal(sulfur_scene_instance_resolve_material(first, sibling, 0, NULL, &resolved_material), SULFUR_STATUS_SUCCESS);
    assert_float_equal(resolved_material->pbr.roughness, .5f, 0.f);
    assert_int_equal(sulfur_scene_instance_set_definitions_material(first, definitions, 2, &material), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_material_revision(first), revision + 1);
    assert_int_equal(sulfur_scene_instance_resolve_material(first, root, 0, NULL, &resolved_material), SULFUR_STATUS_SUCCESS);
    assert_float_equal(resolved_material->pbr.roughness, .75f, 0.f);
    assert_int_equal(sulfur_scene_instance_resolve_material(first, sibling, 0, NULL, &resolved_material), SULFUR_STATUS_SUCCESS);
    assert_float_equal(resolved_material->pbr.roughness, .75f, 0.f);
    assert_int_equal(sulfur_scene_instance_resolve_material(second, sibling, 0, NULL, &resolved_material), SULFUR_STATUS_SUCCESS);
    assert_float_equal(resolved_material->pbr.roughness, 1.f, 0.f);

    environment.settings.background_visible = true;
    assert_int_equal(sulfur_scene_instance_set_environment(first, &environment), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_scene_instance_get_environment(first)->settings.background_visible);
    assert_false(sulfur_scene_instance_get_environment(second)->settings.background_visible);
    sulfur_scene_instance_reset(first);
    assert_int_equal(sulfur_scene_instance_resolve_material(first, sibling, 0U, NULL, &resolved_material), SULFUR_STATUS_SUCCESS);
    assert_float_equal(resolved_material->pbr.roughness, 1.f, 0.f);
    assert_false(sulfur_scene_instance_get_environment(first)->settings.background_visible);
    sulfur_scene_instance_destroy(first);
    sulfur_scene_instance_destroy(second);
    sulfur_scene_destroy(scene);
}

static void test_camera_bindings(void **state)
{
    (void)state;
    sulfur_scene *scene;
    assert_int_equal(sulfur_scene_create(NULL,&scene),SULFUR_STATUS_SUCCESS);
    sulfur_scene_camera authored = {.vertical_fov = 1, .near_plane = .5f, .far_plane = 90,
        .retain_camera_offset = true, .center_of_rotation = {2,0,0}};
    uint32_t camera, first, second, third;
    assert_int_equal(sulfur_scene_add_camera(scene,&authored,&camera),SULFUR_STATUS_SUCCESS);
    sulfur_scene_node node = sulfur_scene_node_default();
    node.camera = camera;
    node.local = sulfur_transform_translation_f32((sulfur_vec3f){0,0,10});
    assert_int_equal(sulfur_scene_add_node(scene,&node,&first),SULFUR_STATUS_SUCCESS);
    node.local = sulfur_transform_translation_f32((sulfur_vec3f){10,0,10});
    authored.retain_camera_offset = false;
    assert_int_equal(sulfur_scene_add_camera(scene,&authored,&node.camera),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_node(scene,&node,&second),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_node(scene,&node,&third),SULFUR_STATUS_SUCCESS);

    sulfur_scene_instance *instance, *separate;
    const sulfur_scene_asset *asset = sulfur_scene_get_asset(scene);
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset,&separate),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_bind_viewpoint(instance,first,1,SULFUR_SCENE_CAMERA_TELEPORT,1,0),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_binding(separate,SULFUR_SCENE_BIND_VIEWPOINT).occurrence,UINT32_MAX);
    assert_int_equal(sulfur_scene_instance_bind(instance,SULFUR_SCENE_BIND_BACKGROUND,third,true,1),SULFUR_STATUS_SUCCESS);
    sulfur_scene_camera_pose pose;
    assert_int_equal(sulfur_scene_instance_camera_pose(instance,first,1,&pose),SULFUR_STATUS_SUCCESS);
    pose.origin.x = 2;
    assert_int_equal(sulfur_scene_instance_set_camera_pose(instance,first,1,&pose),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_bind_viewpoint(instance,second,1,SULFUR_SCENE_CAMERA_LINEAR,10,2),
        SULFUR_STATUS_SUCCESS);
    bool active;
    assert_int_equal(sulfur_scene_instance_advance_camera(instance,1,11,&active),SULFUR_STATUS_SUCCESS);
    assert_true(active);
    assert_int_equal(sulfur_scene_instance_camera_pose(instance,second,1,&pose),SULFUR_STATUS_SUCCESS);
    assert_true(fabs(pose.origin.x - 6) < 1e-12);
    assert_int_equal(sulfur_scene_instance_advance_camera(instance,1,12,&active),SULFUR_STATUS_SUCCESS);
    assert_false(active);
    assert_int_equal(sulfur_scene_instance_bind_viewpoint(instance,first,1,SULFUR_SCENE_CAMERA_TELEPORT,13,0),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_camera_pose(instance,first,1,&pose),SULFUR_STATUS_SUCCESS);
    assert_true(pose.origin.x == 2);
    assert_int_equal(sulfur_scene_instance_bind(instance,SULFUR_SCENE_BIND_VIEWPOINT,first,false,14),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_binding restored = sulfur_scene_instance_binding(instance,SULFUR_SCENE_BIND_VIEWPOINT);
    assert_int_equal(restored.occurrence,second);
    assert_true(restored.time == 14);
    assert_int_equal(sulfur_scene_instance_binding(instance,SULFUR_SCENE_BIND_BACKGROUND).occurrence,third);

    pose.origin = (sulfur_vec3d){1e12,2,20};
    const sulfur_aabbd bounds = {{1e12-3,0,0},{1e12+3,4,2}};
    assert_int_equal(sulfur_scene_camera_frame(&pose,bounds,1),SULFUR_STATUS_SUCCESS);
    assert_true(pose.pivot.x == 1e12 && pose.pivot.z == 1 && pose.origin.z > 2);
    assert_true(pose.far_plane > pose.near_plane);
    sulfur_scene_instance_destroy(separate);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);
}

static void test_navigation(void **state)
{
    (void)state;
    const sulfur_scene_navigation configuration = sulfur_scene_navigation_default();
    const sulfur_scene_navigation restricted = {.mode_count = 1,.modes = {SULFUR_SCENE_NAV_NONE}};
    assert_true(sulfur_scene_navigation_allows(&configuration,SULFUR_SCENE_NAV_FLY));
    assert_false(sulfur_scene_navigation_allows(&restricted,SULFUR_SCENE_NAV_FLY));
    sulfur_scene_camera_pose pose = {.origin = {3,1,10}, .pivot = {3,1,0}, .orientation = {0,0,0,1},
        .vertical_fov = 1, .near_plane = .1f, .far_plane = 100};
    assert_int_equal(sulfur_scene_camera_navigate(NULL,&pose,&configuration,SULFUR_SCENE_NAV_EXAMINE,
        (sulfur_scene_navigation_motion){.yaw = acos(-1)/2}),SULFUR_STATUS_SUCCESS);
    assert_true(fabs(pose.origin.x-13) < 1e-8);
    assert_true(pose.pivot.x == 3 && pose.pivot.y == 1 && pose.pivot.z == 0);
    assert_int_equal(sulfur_scene_camera_navigate(NULL,&pose,&configuration,SULFUR_SCENE_NAV_EXAMINE,
        (sulfur_scene_navigation_motion){.pan_y = .25, .zoom = log(2)}),SULFUR_STATUS_SUCCESS);
    assert_true(fabs(pose.origin.x-8) < 1e-8 && pose.pivot.y > 1);
    pose.orthographic = true;
    pose.orthographic_size = (sulfur_vec2f){8,6};
    assert_int_equal(sulfur_scene_camera_navigate(NULL,&pose,&configuration,SULFUR_SCENE_NAV_EXAMINE,
        (sulfur_scene_navigation_motion){.zoom = log(2)}),SULFUR_STATUS_SUCCESS);
    assert_float_equal(pose.orthographic_size.x,4,1e-6);
    assert_float_equal(pose.orthographic_size.y,3,1e-6);
    sulfur_scene_camera_pose once = pose;
    assert_int_equal(sulfur_scene_camera_navigate(NULL,&once,&configuration,SULFUR_SCENE_NAV_FLY,
        (sulfur_scene_navigation_motion){.seconds = 1,.movement = {1,1,1}}),SULFUR_STATUS_SUCCESS);
    for (int i = 0; i < 10; ++i) {
        assert_int_equal(sulfur_scene_camera_navigate(NULL,&pose,&configuration,SULFUR_SCENE_NAV_FLY,
            (sulfur_scene_navigation_motion){.seconds = .1,.movement = {1,1,1}}),SULFUR_STATUS_SUCCESS);
    }
    assert_true(sulfur_vec3d_length(sulfur_vec3d_sub(pose.origin,once.origin)) < 1e-10);
    const sulfur_fog linear = {.enabled = true,.color = {1,1,1},.visibility_range = 20};
    const float distances[] = {0,5,10,20}, transmissions[] = {1,.75f,.5f,0};
    for (unsigned i = 0; i < 4; ++i) assert_float_equal(sulfur_fog_transmission(&linear,distances[i]),transmissions[i],1e-6);
    sulfur_fog exponential = linear;
    exponential.mode = SULFUR_FOG_EXPONENTIAL;
    assert_float_equal(sulfur_fog_transmission(&exponential,10),.36787944f,1e-6);
    assert_float_equal(sulfur_fog_transmission(&exponential,20),0,1e-6);
    exponential.visibility_range = 0;
    assert_float_equal(sulfur_fog_transmission(&exponential,20),1,1e-6);
}

static void test_camera_picking(void **state)
{
    (void)state;
    const sulfur_vec3f positions[] = {{-1,-1,0},{1,-1,0},{-1,1,0}};
    const sulfur_vec3f normals[] = {{0,0,1},{0,0,1},{0,0,1}};
    const sulfur_vec2f uv[] = {{0,0},{1,0},{0,1}};
    const uint32_t indices[] = {0,1,2};
    const sulfur_mesh_section section = {.material = UINT32_MAX,.index_count = 3,.topology = SULFUR_MESH_TRIANGLES,.single_sided = true};
    const sulfur_scene_mesh mesh = {.geometry = {.positions = positions,.normals = normals,.texcoords = uv,
        .indices = indices,.sections = &section,.vertex_count = 3,.index_count = 3,.section_count = 1,
        .bounds.box = {{-1,-1,0},{1,1,0}}}};
    sulfur_scene *scene;
    assert_int_equal(sulfur_scene_create(NULL,&scene),SULFUR_STATUS_SUCCESS);
    uint32_t resource, triangle, parent, near, far;
    assert_int_equal(sulfur_scene_add_mesh(scene,&mesh,&resource),SULFUR_STATUS_SUCCESS);
    sulfur_scene_node node = sulfur_scene_node_default();
    node.mesh = resource;
    assert_int_equal(sulfur_scene_add_definition(scene,&node,&triangle),SULFUR_STATUS_SUCCESS);
    node = sulfur_scene_node_default();
    assert_int_equal(sulfur_scene_add_node(scene,&node,&parent),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene,triangle,parent,&near),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene,triangle,UINT32_MAX,&far),SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(sulfur_scene_get_asset(scene),&instance),SULFUR_STATUS_SUCCESS);
    const double origin = 1e12;
    assert_int_equal(sulfur_scene_instance_set_root_f64(instance,sulfur_transform_translation_f64((sulfur_vec3d){origin,0,0})),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_local_f64(instance,parent,sulfur_transform_translation_f64((sulfur_vec3d){0,0,1})),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance),SULFUR_STATUS_SUCCESS);
    sulfur_scene_camera_pose pose = {.origin = {origin-.5,-.5,5},.orientation = {0,0,0,1},.vertical_fov = 1,
        .near_plane = .125f,.far_plane = 100};
    const sulfur_scene_viewport viewport = {20,30,200,100};
    sulfur_scene_pick_hit hit[2];
    size_t count;
    sulfur_rayd ray;
    double limit;
    assert_int_equal(sulfur_scene_camera_pointer_ray(&pose,viewport,(sulfur_vec2d){120,80},&ray,&limit),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_pick(instance,ray,limit,NULL,NULL,hit,2,&count),SULFUR_STATUS_SUCCESS);
    assert_int_equal(count,2);
    assert_int_equal(hit[0].occurrence,near);
    assert_int_equal(hit[1].occurrence,far);
    assert_int_equal(hit[0].definition,triangle);
    assert_int_equal(hit[0].mesh,resource);
    assert_int_equal(hit[0].triangle,0);
    assert_true(hit[0].distance == 3.875 && hit[0].position.x == origin-.5 && hit[0].position.z == 1);
    assert_true(hit[0].normal.z == 1 && hit[0].barycentric.x == .5);
    assert_true(hit[0].has_texcoord && hit[0].texcoord.x == .25 && hit[0].texcoord.y == .25);
    bool found;
    assert_int_equal(sulfur_scene_instance_pick_viewport(instance,&pose,viewport,(sulfur_vec2d){120,80},true,
        NULL,NULL,&ray,hit,&found),SULFUR_STATUS_SUCCESS);
    assert_true(found && hit[0].occurrence == near);
    assert_true(sulfur_scene_instance_within(instance,near,parent));
    assert_false(sulfur_scene_instance_within(instance,far,parent));
    sulfur_vec3d point, normal;
    assert_int_equal(sulfur_scene_instance_local_hit(instance,parent,&hit[0],&point,&normal),SULFUR_STATUS_SUCCESS);
    assert_true(point.x == -.5 && point.y == -.5 && point.z == 0 && normal.z == 1);
    assert_int_equal(sulfur_scene_instance_pick_viewport(instance,&pose,viewport,(sulfur_vec2d){19,80},true,
        NULL,NULL,&ray,hit,&found),SULFUR_STATUS_SUCCESS);
    assert_false(found);
    pose.orthographic = true;
    pose.orthographic_size = (sulfur_vec2f){4,2};
    assert_int_equal(sulfur_scene_camera_pointer_ray(&pose,viewport,(sulfur_vec2d){145,55},&ray,&limit),SULFUR_STATUS_SUCCESS);
    assert_true(ray.origin.x == origin && ray.origin.y == 0 && ray.direction.z == -1);
    assert_int_equal(sulfur_scene_instance_pick(instance,ray,limit,NULL,NULL,hit,1,&count),SULFUR_STATUS_SUCCESS);
    assert_int_equal(count,1);
    ray.origin.x += .75;
    ray.origin.y += .75;
    assert_int_equal(sulfur_scene_instance_pick(instance,ray,limit,NULL,NULL,hit,1,&count),SULFUR_STATUS_SUCCESS);
    assert_int_equal(count,0);
    ray.origin = (sulfur_vec3d){origin-.5,-.5,-1};
    ray.direction.z = 1;
    assert_int_equal(sulfur_scene_instance_pick(instance,ray,limit,NULL,NULL,hit,1,&count),SULFUR_STATUS_SUCCESS);
    assert_int_equal(count,0);
    assert_int_equal(sulfur_scene_instance_intersect(instance,ray,limit,hit,2,&count),SULFUR_STATUS_SUCCESS);
    assert_int_equal(count,2);
    assert_true(hit[0].occurrence == far && hit[1].occurrence == near && hit[0].normal.z == 1);
    assert_int_equal(sulfur_scene_instance_intersect(instance,ray,limit,hit,0,&count),SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_instance_set_visible(instance,parent,false),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance),SULFUR_STATUS_SUCCESS);
    ray.origin.z = 3;
    ray.direction.z = -1;
    assert_int_equal(sulfur_scene_instance_pick(instance,ray,limit,NULL,NULL,hit,2,&count),SULFUR_STATUS_SUCCESS);
    assert_int_equal(count,1);
    assert_int_equal(hit[0].occurrence,far);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);
}

struct region_crossings {
    unsigned count;
    double time[2];
    sulfur_scene_region_change change[2];
};

static void record_region_crossing(uint32_t occurrence, double time, sulfur_scene_region_change change,
    sulfur_scene_region_pose pose, void *user)
{
    struct region_crossings *crossings = user;
    assert_int_equal(occurrence, 7);
    assert_true(fabs(pose.position.x) == 1);
    assert_true(crossings->count < 2);
    const unsigned index = crossings->count++;
    crossings->time[index] = time;
    crossings->change[index] = change;
}

static void test_region_crossings(void **state)
{
    (void)state;
    const sulfur_vec3d center = {0}, size = {2, 2, 2};
    const sulfur_mat4d world = sulfur_transform_translation_f64((sulfur_vec3d){1000,0,0});
    const sulfur_mat4d from = sulfur_transform_translation_f64((sulfur_vec3d){996,0,0});
    const sulfur_mat4d to = sulfur_transform_translation_f64((sulfur_vec3d){1004,0,0});
    sulfur_scene_region_sample sample = {0};
    sulfur_scene_region_span span = {.occurrence = 7};
    assert_false(sulfur_scene_region_track(center, size, world, from, NULL, false, &sample, &span));
    assert_true(sulfur_scene_region_track(center, size, world, to, NULL, true, &sample, &span));
    struct region_crossings crossings = {0};
    sulfur_scene_region_transitions(&span, 1, 1, 9, false, UINT32_MAX,
        (sulfur_scene_region_pose){0}, true, record_region_crossing, &crossings);
    assert_int_equal(crossings.count, 2);
    assert_int_equal(crossings.change[0], SULFUR_SCENE_REGION_ENTER);
    assert_int_equal(crossings.change[1], SULFUR_SCENE_REGION_EXIT);
    assert_true(crossings.time[0] == 4 && crossings.time[1] == 6);
}

static void test_append_resources(void **state)
{
    (void)state;
    sulfur_scene *scene;
    assert_int_equal(sulfur_scene_create(NULL, &scene), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_camera camera = {.near_plane = 1, .far_plane = 8};
    const sulfur_scene_mesh mesh = {.name = "borrowed"};
    sulfur_scene_light light = sulfur_scene_light_default(SULFUR_LIGHT_POINT);
    light.attenuation_unit_meters = 2;
    light.intensity = -1;
    const sulfur_scene_asset source = {.unit_meters = 2, .cameras = &camera, .camera_count = 1,
        .meshes = &mesh, .mesh_count = 1, .lights = &light, .light_count = 1};
    sulfur_scene_resource_offsets offsets;
    assert_int_equal(sulfur_scene_append_resources(scene, &source, NULL, 0, &offsets), SULFUR_STATUS_INVALID_ARGUMENT);
    light.intensity = 1;
    assert_int_equal(sulfur_scene_append_resources(scene, &source, NULL, 0, &offsets), SULFUR_STATUS_SUCCESS);
    assert_int_equal(offsets.camera, 0);
    assert_int_equal(offsets.mesh, 0);
    assert_int_equal(offsets.light, 0);
    const sulfur_scene_asset *asset = sulfur_scene_get_asset(scene);
    assert_int_equal(asset->camera_count, 1);
    assert_int_equal(asset->mesh_count, 1);
    assert_int_equal(asset->light_count, 1);
    assert_true(asset->cameras[0].near_plane == 2 && asset->cameras[0].far_plane == 16);
    assert_true(asset->lights[0].attenuation_unit_meters == 1);
    sulfur_scene_destroy(scene);
}

static void test_constrained_scene_drag(void **state)
{
    (void)state;
    sulfur_scene_drag drag;
    const sulfur_mat4d world = sulfur_transform_translation_f64((sulfur_vec3d){10,0,0});
    const sulfur_quatd identity = sulfur_quatd_identity();
    assert_int_equal(sulfur_scene_drag_begin_oriented(&drag,SULFUR_SCENE_DRAG_PLANE,world,identity,
        (sulfur_rayd){{10,0,5},{0,0,-1}},(sulfur_vec3d){10,0,1},0),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_drag_constraints constraints = {.offset={1,0,0},.minimum={-2,-1},.maximum={2,1}};
    sulfur_scene_drag_result result;
    assert_true(sulfur_scene_drag_move_constrained(&drag,(sulfur_rayd){{14,3,5},{0,0,-1}},identity,&constraints,&result));
    assert_true(result.track.x == 4 && result.track.y == 3 && result.track.z == 1);
    assert_true(result.translation.x == 2 && result.translation.y == 1 && result.translation.z == 0);
}

static void test_spatial_drag_and_regions(void **state)
{
    (void)state;
    sulfur_scene_drag drag;
    const sulfur_mat4d identity = sulfur_mat4d_identity();
    const sulfur_rayd initial = {{0,0,5},{0,0,-1}};
    assert_int_equal(sulfur_scene_drag_begin(&drag,SULFUR_SCENE_DRAG_PLANE,identity,initial,
        (sulfur_vec3d){0,0,1},0),SULFUR_STATUS_SUCCESS);
    sulfur_vec3d track, translation;
    sulfur_quatd rotation;
    assert_true(sulfur_scene_drag_move(&drag,(sulfur_rayd){{-4,3,5},{0,0,-1}},&track,&translation,&rotation));
    assert_true(track.z == 1 && translation.x == -4 && translation.y == 3 && translation.z == 0);
    sulfur_scene_drag_end(&drag);
    assert_false(sulfur_scene_drag_move(&drag,initial,&track,&translation,&rotation));

    const sulfur_rayd disk = {{.01,5,-1},{0,-1,0}};
    assert_int_equal(sulfur_scene_drag_begin(&drag,SULFUR_SCENE_DRAG_CYLINDER,identity,disk,
        (sulfur_vec3d){.01,0,-1},.5),SULFUR_STATUS_SUCCESS);
    assert_true(drag.disk);
    assert_true(sulfur_scene_drag_move(&drag,(sulfur_rayd){{-.01,5,-1},{0,-1,0}},&track,&translation,&rotation));
    assert_true(fabs(drag.angle-2*atan(.01)) < 1e-9);
    assert_int_equal(sulfur_scene_drag_begin(&drag,SULFUR_SCENE_DRAG_SPHERE,identity,initial,
        (sulfur_vec3d){0,0,1},0),SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_scene_drag_move(&drag,(sulfur_rayd){{0,0,-5},{0,0,1}},&track,&translation,&rotation));
    assert_true(track.z == -1 && fabs(rotation.w) < 1e-12);

    double enter, exit;
    const sulfur_vec3d center = {0}, size = {2,2,2};
    assert_true(sulfur_scene_region_clip(center,size,(sulfur_vec3d){-4,0,0},(sulfur_vec3d){4,0,0},&enter,&exit));
    assert_true(enter == .375 && exit == .625);
    assert_false(sulfur_scene_region_clip(center,(sulfur_vec3d){0,2,2},center,center,&enter,&exit));
    sulfur_scene_camera_pose pose = {.origin={0,0,5},.orientation={0,0,0,1},.vertical_fov=1,
        .near_plane=.125f,.far_plane=40};
    sulfur_mat4d world = sulfur_transform_compose_f64(sulfur_transform_translation_f64((sulfur_vec3d){3,0,0}),
        sulfur_transform_rotate_z_f64(.7));
    assert_true(sulfur_scene_region_visible(center,size,world,&pose,1));
    pose.orthographic = true;
    pose.orthographic_size = (sulfur_vec2f){2,2};
    assert_false(sulfur_scene_region_visible(center,size,world,&pose,1));
    pose.orthographic_center.x = 2;
    assert_true(sulfur_scene_region_visible(center,size,world,&pose,1));
    world.m[11] = 6;
    assert_false(sulfur_scene_region_visible(center,(sulfur_vec3d){2,2,1},world,&pose,1));
}

static void test_runtime_state_inspection(void **state)
{
    (void)state;
    sulfur_scene *scene;
    assert_int_equal(sulfur_scene_create(NULL,&scene),SULFUR_STATUS_SUCCESS);
    sulfur_scene_node desc = sulfur_scene_node_default();
    desc.switch_node = true;
    desc.switch_choice = 0;
    uint32_t group, leaf, other, edge, root;
    assert_int_equal(sulfur_scene_add_definition(scene,&desc,&group),SULFUR_STATUS_SUCCESS);
    desc = sulfur_scene_node_default();
    assert_int_equal(sulfur_scene_add_definition(scene,&desc,&leaf),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_definition(scene,&desc,&other),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_definition_child(scene,group,leaf,&edge),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_definition_child(scene,group,other,&edge),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene,group,UINT32_MAX,&root),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_scene_get_asset(scene);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    const uint32_t first = sulfur_scene_next_child(asset,root,UINT32_MAX);
    const uint32_t second = sulfur_scene_next_child(asset,root,first);
    assert_int_equal(sulfur_scene_instance_update(instance),SULFUR_STATUS_SUCCESS);
    sulfur_scene_definition_state definition;
    assert_int_equal(sulfur_scene_instance_get_definition_state(instance,group,&definition),SULFUR_STATUS_SUCCESS);
    assert_true(definition.switch_node);
    assert_int_equal(definition.switch_choice,0);
    assert_false(definition.switch_overridden);
    assert_true(definition.collision_enabled);
    assert_false(definition.collision_overridden);
    sulfur_scene_occurrence_state occurrence;
    assert_int_equal(sulfur_scene_instance_get_occurrence_state(instance,first,&occurrence),SULFUR_STATUS_SUCCESS);
    assert_int_equal(occurrence.definition,leaf);
    assert_true(occurrence.switch_selected);
    assert_true(occurrence.effective_visible);
    assert_true(occurrence.effective_collision);
    assert_int_equal(sulfur_scene_instance_get_occurrence_state(instance,second,&occurrence),SULFUR_STATUS_SUCCESS);
    assert_false(occurrence.switch_selected);
    assert_true(occurrence.visible);
    assert_false(occurrence.effective_visible);

    assert_int_equal(sulfur_scene_instance_set_switch(instance,group,1),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_collision_enabled(instance,group,false),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_definition_visible(instance,other,false),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_hidden(instance,first,true),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_definition_state(instance,group,&definition),SULFUR_STATUS_SUCCESS);
    assert_int_equal(definition.switch_choice,1);
    assert_true(definition.switch_overridden);
    assert_false(definition.collision_enabled);
    assert_true(definition.collision_overridden);
    assert_int_equal(sulfur_scene_instance_get_definition_state(instance,other,&definition),SULFUR_STATUS_SUCCESS);
    assert_false(definition.visible);
    assert_true(definition.visible_overridden);
    assert_int_equal(sulfur_scene_instance_get_occurrence_state(instance,second,&occurrence),SULFUR_STATUS_SUCCESS);
    assert_true(occurrence.switch_selected);
    assert_false(occurrence.visible);
    assert_false(occurrence.visibility_overridden);
    assert_false(occurrence.effective_visible);
    assert_true(occurrence.collision_enabled);
    assert_false(occurrence.effective_collision);
    assert_int_equal(sulfur_scene_instance_set_visible(instance,second,true),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_occurrence_state(instance,second,&occurrence),SULFUR_STATUS_SUCCESS);
    assert_true(occurrence.visible);
    assert_true(occurrence.visibility_overridden);
    assert_true(occurrence.effective_visible);
    assert_int_equal(sulfur_scene_instance_get_occurrence_state(instance,first,&occurrence),SULFUR_STATUS_SUCCESS);
    assert_true(occurrence.hidden);
    assert_false(occurrence.switch_selected);
    sulfur_scene_navigation navigation;
    assert_int_equal(sulfur_scene_instance_get_definition_navigation(instance,group,&navigation,NULL),
        SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_scene_instance_get_definition_state(instance,99,&definition),SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);
}

static void test_runtime_hierarchy(void **state)
{
    (void)state;
    sulfur_scene *scene;
    assert_int_equal(sulfur_scene_create(NULL,&scene),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_set_limits(scene,&(const sulfur_scene_limits){4,16}),SULFUR_STATUS_SUCCESS);
    sulfur_scene_node desc = sulfur_scene_node_default();
    desc.switch_node = true;
    desc.switch_choice = 0;
    uint32_t group, leaf, a, b, outside, edge;
    assert_int_equal(sulfur_scene_add_definition(scene,&desc,&group),SULFUR_STATUS_SUCCESS);
    desc = sulfur_scene_node_default();
    assert_int_equal(sulfur_scene_add_definition(scene,&desc,&leaf),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_definition_child(scene,group,leaf,&edge),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene,group,UINT32_MAX,&a),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene,group,UINT32_MAX,&b),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene,leaf,UINT32_MAX,&outside),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *original = sulfur_scene_get_asset(scene);
    sulfur_scene_instance *first, *other;
    assert_int_equal(sulfur_scene_instance_create(original,&first),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(original,&other),SULFUR_STATUS_SUCCESS);
    const uint32_t child_a = sulfur_scene_next_child(original,a,UINT32_MAX);
    const uint32_t child_b = sulfur_scene_next_child(original,b,UINT32_MAX);
    assert_int_equal(sulfur_scene_instance_set_local_f64(first,child_a,
        sulfur_transform_translation_f64((sulfur_vec3d){1e12,2,0})),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_local_f64(first,outside,
        sulfur_transform_translation_f64((sulfur_vec3d){5,0,0})),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_definition_visible(first,leaf,true),SULFUR_STATUS_SUCCESS);
    uint32_t added;
    desc = sulfur_scene_node_default();
    desc.local = sulfur_transform_translation_f32((sulfur_vec3f){0,0,3});
    assert_int_equal(sulfur_scene_instance_add_definition(first,&desc,&added),SULFUR_STATUS_SUCCESS);
    assert_true(added > leaf);
    assert_ptr_equal(sulfur_scene_instance_get_source_asset(first),original);
    assert_ptr_equal(sulfur_scene_instance_get_asset(other),original);
    uint64_t revision = sulfur_scene_instance_structure_revision(first);
    assert_int_equal(sulfur_scene_instance_add_definition_children(first,group,(uint32_t[]){added,group},2),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_true(sulfur_scene_instance_structure_revision(first) == revision);
    assert_int_equal(sulfur_scene_instance_get_asset(first)->node_count,5);
    assert_int_equal(sulfur_scene_instance_add_definition_children(first,group,&added,1),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *working = sulfur_scene_instance_get_asset(first);
    assert_int_equal(working->node_count,7);
    assert_int_equal(original->node_count,5);
    const uint32_t new_a = sulfur_scene_next_child(working,a,child_a);
    const uint32_t new_b = sulfur_scene_next_child(working,b,child_b);
    assert_true(new_a >= 5 && new_b >= 5 && new_a != new_b);
    assert_int_equal(sulfur_scene_instance_remove_definition(first,added),SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(sulfur_scene_instance_set_definition_children(first,group,(uint32_t[]){added,leaf},2),
        SULFUR_STATUS_SUCCESS);
    working = sulfur_scene_instance_get_asset(first);
    assert_int_equal(sulfur_scene_next_child(working,a,UINT32_MAX),new_a);
    assert_int_equal(sulfur_scene_next_child(working,a,new_a),child_a);
    bool visible;
    assert_int_equal(sulfur_scene_instance_get_visible(first,new_a,&visible),SULFUR_STATUS_SUCCESS);
    assert_true(visible);
    assert_int_equal(sulfur_scene_instance_get_visible(first,child_a,&visible),SULFUR_STATUS_SUCCESS);
    assert_false(visible);
    assert_int_equal(sulfur_scene_instance_set_parent(first,child_a,outside),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_parent(first,child_a),outside);
    assert_int_equal(sulfur_scene_instance_set_parent(first,outside,child_a),SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_mat4d world;
    assert_int_equal(sulfur_scene_instance_get_world_f64(first,child_a,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_true(world.m[3] == 1e12+5 && world.m[7] == 2);
    assert_int_equal(sulfur_scene_instance_remove_definition_children(first,group,&leaf,1),SULFUR_STATUS_SUCCESS);
    working = sulfur_scene_instance_get_asset(first);
    assert_true(sulfur_scene_occurrence_exists(working,child_a));
    assert_false(sulfur_scene_occurrence_exists(working,child_b));
    assert_int_equal(sulfur_scene_instance_remove_occurrence(first,outside),SULFUR_STATUS_SUCCESS);
    working = sulfur_scene_instance_get_asset(first);
    assert_false(sulfur_scene_occurrence_exists(working,child_a));
    assert_false(sulfur_scene_occurrence_exists(working,outside));
    assert_true(sulfur_scene_occurrence_exists(working,new_b));
    assert_int_equal(sulfur_scene_instance_remove_definition(first,leaf),SULFUR_STATUS_SUCCESS);
    uint32_t replacement, instance;
    assert_int_equal(sulfur_scene_instance_add_definition(first,&desc,&replacement),SULFUR_STATUS_SUCCESS);
    assert_true(replacement > added);
    assert_int_equal(sulfur_scene_instance_instantiate(first,replacement,a,&instance),SULFUR_STATUS_SUCCESS);
    assert_true(instance > new_a && instance > new_b);
    assert_int_equal(sulfur_scene_instance_get_world_f64(first,instance,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_true(world.m[11] == 3);
    sulfur_scene_instance_reset(first);
    assert_int_equal(sulfur_scene_instance_update(first),SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_scene_occurrence_exists(sulfur_scene_instance_get_asset(first),instance));
    assert_true(sulfur_scene_occurrence_exists(sulfur_scene_instance_get_asset(other),child_b));
    sulfur_scene_instance_destroy(other);
    sulfur_scene_destroy(scene);
    sulfur_scene_instance_destroy(first);
}

static void count_subscene_release(void *owner)
{
    unsigned *releases = owner;
    ++*releases;
}

static void test_scoped_visibility(void **state)
{
    (void)state;
    sulfur_scene *scene;
    assert_int_equal(sulfur_scene_create(NULL, &scene), SULFUR_STATUS_SUCCESS);
    sulfur_scene_node node = sulfur_scene_node_default();
    uint32_t root_definition, leaf_definition, left, right, edge;
    assert_int_equal(sulfur_scene_add_definition(scene, &node, &root_definition), SULFUR_STATUS_SUCCESS);
    node.name = "Leaf";
    assert_int_equal(sulfur_scene_add_definition(scene, &node, &leaf_definition), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_definition_child(scene, root_definition, leaf_definition, &edge), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene, root_definition, UINT32_MAX, &left), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene, root_definition, UINT32_MAX, &right), SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(sulfur_scene_get_asset(scene), &instance), SULFUR_STATUS_SUCCESS);
    uint32_t left_leaf, right_leaf, found;
    assert_int_equal(sulfur_scene_instance_find_occurrence(instance, left, "Leaf", &left_leaf), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_find_occurrence(instance, right, "Leaf", &right_leaf), SULFUR_STATUS_SUCCESS);
    assert_int_not_equal(left_leaf, right_leaf);
    assert_int_equal(sulfur_scene_instance_find_occurrence(instance, left_leaf, "Missing", &found), SULFUR_STATUS_SUCCESS);
    assert_int_equal(found, UINT32_MAX);

    assert_int_equal(sulfur_scene_instance_set_hidden(instance, left, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance), SULFUR_STATUS_SUCCESS);
    bool visible;
    assert_int_equal(sulfur_scene_instance_get_visible(instance, left_leaf, &visible), SULFUR_STATUS_SUCCESS);
    assert_false(visible);
    assert_int_equal(sulfur_scene_instance_get_visible(instance, right_leaf, &visible), SULFUR_STATUS_SUCCESS);
    assert_true(visible);
    assert_int_equal(sulfur_scene_instance_set_definition_visible(instance, leaf_definition, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_hidden(instance, left, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_visible(instance, left_leaf, &visible), SULFUR_STATUS_SUCCESS);
    assert_false(visible);
    assert_int_equal(sulfur_scene_instance_set_definition_visible(instance, leaf_definition, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_visible(instance, left_leaf, &visible), SULFUR_STATUS_SUCCESS);
    assert_true(visible);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);
}

static void test_subscene_publication(void **state)
{
    (void)state;
    sulfur_scene *scene;
    sulfur_scene_instance *instance;
    uint32_t parent, root;
    const sulfur_scene_node node = sulfur_scene_node_default();
    assert_int_equal(sulfur_scene_create(NULL, &scene), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_set_axes(scene, (sulfur_scene_axes){
        SULFUR_SCENE_AXIS_POSITIVE_X, SULFUR_SCENE_AXIS_POSITIVE_Y, SULFUR_SCENE_AXIS_POSITIVE_Z}, 1.),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_definition(scene, &node, &parent), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene, parent, UINT32_MAX, &root), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(sulfur_scene_get_asset(scene), &instance), SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *independent;
    assert_int_equal(sulfur_scene_instance_create(sulfur_scene_get_asset(scene), &independent), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *original = sulfur_scene_instance_get_asset(independent);

    sulfur_scene_node nodes[] = {node, node};
    nodes[1].parent = 0;
    nodes[1].local = sulfur_transform_translation_f32((sulfur_vec3f){2,0,0});
    nodes[1].name = "Tip";
    const sulfur_scene_asset child = {.nodes = nodes, .node_count = 2, .unit_meters = 3.,
        .axes = {SULFUR_SCENE_AXIS_POSITIVE_Z, SULFUR_SCENE_AXIS_POSITIVE_Y, SULFUR_SCENE_AXIS_POSITIVE_X}};
    sulfur_scene_subscene_mapping mapping;
    unsigned releases = 0;
    assert_int_equal(sulfur_scene_instance_replace_subscene(instance, parent, &child, 0.,
        count_subscene_release, &releases, &mapping), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *published = sulfur_scene_instance_get_asset(instance), *source;
    assert_int_equal(sulfur_scene_get_subscene(published, parent, &source, &mapping), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(source, &child);
    const uint32_t occurrence = sulfur_scene_next_occurrence(published, mapping.definition + 1, UINT32_MAX);
    sulfur_mat4d world;
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance, occurrence, &world, NULL), SULFUR_STATUS_SUCCESS);
    assert_true(world.m[3] == 0. && world.m[11] == 6.);
    assert_true(world.m[2] == 3. && world.m[8] == 3.);
    uint32_t found;
    assert_int_equal(sulfur_scene_instance_find_occurrence(instance, root, "Tip", &found), SULFUR_STATUS_SUCCESS);
    assert_int_equal(found, occurrence);
    assert_ptr_equal(sulfur_scene_instance_get_asset(independent), original);
    assert_int_equal(sulfur_scene_get_subscene(original, parent, &source, &mapping), SULFUR_STATUS_SUCCESS);
    assert_null(source);
    assert_false(sulfur_scene_occurrence_exists(original, occurrence));
    sulfur_scene_instance_destroy(independent);

    sulfur_scene_node invalid = node;
    invalid.parent = 0;
    const sulfur_scene_asset broken = {.nodes = &invalid, .node_count = 1, .unit_meters = 1};
    assert_int_equal(sulfur_scene_instance_replace_subscene(instance, parent, &broken, 1,
        count_subscene_release, &releases, &mapping), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_ptr_equal(sulfur_scene_instance_get_asset(instance), published);
    assert_int_equal(releases, 0);
    assert_int_equal(sulfur_scene_instance_set_definition_children(instance, parent, NULL, 0), SULFUR_STATUS_SUCCESS);
    assert_int_equal(releases, 1);
    published = sulfur_scene_instance_get_asset(instance);
    assert_false(sulfur_scene_occurrence_exists(published, occurrence));
    assert_int_equal(sulfur_scene_get_subscene(published, parent, &source, &mapping), SULFUR_STATUS_SUCCESS);
    assert_null(source);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);
    assert_int_equal(releases, 1);
}

#ifdef __linux__
static void test_runtime_hierarchy_allocation_failure(void **state)
{
    (void)state;
    for (unsigned fault = 0; fault < 24; ++fault) {
        sulfur_scene *scene;
        sulfur_scene_instance *instance;
        uint32_t group, child, occurrence;
        const sulfur_scene_node desc = sulfur_scene_node_default();
        assert_int_equal(sulfur_scene_create(NULL,&scene),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_scene_add_definition(scene,&desc,&group),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_scene_add_definition(scene,&desc,&child),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_scene_instantiate(scene,group,UINT32_MAX,&occurrence),SULFUR_STATUS_SUCCESS);
        const sulfur_scene_asset *source = sulfur_scene_get_asset(scene);
        assert_int_equal(sulfur_scene_instance_create(source,&instance),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_scene_instance_set_definition_visible(instance,group,false),SULFUR_STATUS_SUCCESS);
        remaining = fault;
        failing = true;
        const sulfur_status status = sulfur_scene_instance_add_definition_children(instance,group,&child,1);
        failing = false;
        if (status != SULFUR_STATUS_SUCCESS) {
            assert_int_equal(status,SULFUR_STATUS_ALLOCATION_FAILED);
            assert_ptr_equal(sulfur_scene_instance_get_asset(instance),source);
            assert_int_equal(sulfur_scene_instance_structure_revision(instance),0);
            assert_int_equal(sulfur_scene_instance_add_definition_children(instance,group,&child,1),SULFUR_STATUS_SUCCESS);
        }
        const sulfur_scene_asset *working = sulfur_scene_instance_get_asset(instance);
        assert_int_equal(working->node_count,2);
        uint32_t actual = sulfur_scene_next_child(working,occurrence,UINT32_MAX);
        bool visible;
        assert_int_equal(sulfur_scene_instance_get_visible(instance,actual,&visible),SULFUR_STATUS_SUCCESS);
        assert_false(visible);
        sulfur_scene_instance_destroy(instance);
        sulfur_scene_destroy(scene);
    }
}
#endif

static void test_instance_convention(void **state)
{
    (void)state;
    sulfur_scene_node nodes[] = {sulfur_scene_node_default(), sulfur_scene_node_default()};
    nodes[0].local = sulfur_transform_translation_f32((sulfur_vec3f){1, 2, 3});
    nodes[1].parent = 0;
    nodes[1].local = sulfur_transform_translation_f32((sulfur_vec3f){0, 1, 0});
    const sulfur_scene_axes authored = {
        SULFUR_SCENE_AXIS_POSITIVE_X, SULFUR_SCENE_AXIS_POSITIVE_Y, SULFUR_SCENE_AXIS_POSITIVE_Z};
    const sulfur_scene_axes target = {
        SULFUR_SCENE_AXIS_POSITIVE_X, SULFUR_SCENE_AXIS_POSITIVE_Z, SULFUR_SCENE_AXIS_POSITIVE_Y};
    const sulfur_scene_asset asset = {.nodes = nodes, .node_count = 2, .axes = authored, .unit_meters = 0.5};
    sulfur_scene_instance *first, *second;
    assert_int_equal(sulfur_scene_instance_create(&asset, &first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(&asset, &second), SULFUR_STATUS_SUCCESS);
    const sulfur_mat4d placement = sulfur_transform_translation_f64((sulfur_vec3d){10, 20, 30});
    assert_int_equal(sulfur_scene_instance_set_root_f64(first, placement), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_axes(first, target, 0.25), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(first), SULFUR_STATUS_SUCCESS);
    sulfur_mat4d matrix;
    assert_int_equal(sulfur_scene_instance_get_root_f64(first, &matrix), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(matrix.m, placement.m, sizeof(matrix.m));
    assert_int_equal(sulfur_scene_instance_get_world_f64(first, 1, &matrix, NULL), SULFUR_STATUS_SUCCESS);
    assert_true(matrix.m[3] == 12 && matrix.m[7] == 26 && matrix.m[11] == 36);
    sulfur_scene_axes actual;
    double units;
    assert_int_equal(sulfur_scene_instance_get_axes(first, &actual, &units), SULFUR_STATUS_SUCCESS);
    assert_int_equal(actual.up, target.up);
    assert_true(units == 0.25);
    assert_int_equal(sulfur_scene_instance_get_axes(second, &actual, &units), SULFUR_STATUS_SUCCESS);
    assert_int_equal(actual.up, authored.up);
    assert_true(units == 0.5);
    assert_int_equal(sulfur_scene_instance_set_axes(first, authored, 0.5), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_world_f64(first, 1, &matrix, NULL), SULFUR_STATUS_SUCCESS);
    assert_true(matrix.m[3] == 11 && matrix.m[7] == 23 && matrix.m[11] == 33);
    sulfur_scene_instance_destroy(second);
    sulfur_scene_instance_destroy(first);
}

static void test_camera_overrides(void **state)
{
    (void)state;
    const sulfur_scene_camera perspective = {
        .vertical_fov = .8f, .near_plane = .1f, .far_plane = 100.f, .forward = {0, 0, -1}, .up = {0, 1, 0},
    };
    const sulfur_scene_camera infinite_far = {
        .vertical_fov = .8f, .near_plane = .1f, .far_plane = INFINITY, .forward = {0, 0, -1}, .up = {0, 1, 0},
    };
    const sulfur_scene_camera ortho = {
        .orthographic = true, .orthographic_size = {4.f, 2.f}, .near_plane = 0.f, .far_plane = 50.f,
        .forward = {0, 0, -1}, .up = {0, 1, 0},
    };
    assert_int_equal(sulfur_scene_camera_validate(&perspective), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_camera_validate(&infinite_far), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_camera_validate(&ortho), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_camera_validate(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_scene_camera invalid = perspective;
    invalid.vertical_fov = 0.f;
    assert_int_equal(sulfur_scene_camera_validate(&invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = perspective;
    invalid.vertical_fov = SULFUR_MATH_PI_F32;
    assert_int_equal(sulfur_scene_camera_validate(&invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = perspective;
    invalid.near_plane = 0.f;
    assert_int_equal(sulfur_scene_camera_validate(&invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = perspective;
    invalid.far_plane = .05f;
    assert_int_equal(sulfur_scene_camera_validate(&invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = ortho;
    invalid.far_plane = INFINITY;
    assert_int_equal(sulfur_scene_camera_validate(&invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = ortho;
    invalid.orthographic_size.y = 0.f;
    assert_int_equal(sulfur_scene_camera_validate(&invalid), SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_scene *scene = NULL;
    assert_int_equal(sulfur_scene_create(NULL, &scene), SULFUR_STATUS_SUCCESS);
    uint32_t cam_id, def_cam, def_plain, occ_a, occ_b, occ_plain;
    assert_int_equal(sulfur_scene_add_camera(scene, &perspective, &cam_id), SULFUR_STATUS_SUCCESS);
    sulfur_scene_node cam_node = sulfur_scene_node_default();
    cam_node.camera = cam_id;
    const sulfur_scene_node plain_node = sulfur_scene_node_default();
    assert_int_equal(sulfur_scene_add_definition(scene, &cam_node, &def_cam), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_definition(scene, &plain_node, &def_plain), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene, def_cam, UINT32_MAX, &occ_a), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene, def_cam, UINT32_MAX, &occ_b), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene, def_plain, UINT32_MAX, &occ_plain), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_scene_get_asset(scene);

    sulfur_scene_instance *first, *second;
    assert_int_equal(sulfur_scene_instance_create(asset, &first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset, &second), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(second), SULFUR_STATUS_SUCCESS);

    const sulfur_scene_camera *current = NULL;
    assert_int_equal(sulfur_scene_instance_get_occurrence_camera(first, occ_plain, &current), SULFUR_STATUS_SUCCESS);
    assert_null(current);
    assert_int_equal(sulfur_scene_instance_set_occurrence_camera(first, occ_plain, &perspective),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_instance_get_camera(first, cam_id + 1U, &current), SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_scene_stats before, after;
    assert_int_equal(sulfur_scene_instance_get_stats(first, &before), SULFUR_STATUS_SUCCESS);
    sulfur_scene_camera shared_edit = perspective;
    shared_edit.vertical_fov = 1.2f;
    shared_edit.near_plane = .5f;
    shared_edit.far_plane = 250.f;
    assert_int_equal(sulfur_scene_instance_set_camera(first, cam_id, &shared_edit), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_stats(first, &after), SULFUR_STATUS_SUCCESS);
    assert_true(after.owned_instance_bytes > before.owned_instance_bytes);

    sulfur_scene_camera_pose pose;
    assert_int_equal(sulfur_scene_instance_camera_pose(first, occ_a, 1.5f, &pose), SULFUR_STATUS_SUCCESS);
    assert_float_equal(pose.vertical_fov, 1.2f, 1e-6f);
    assert_float_equal(pose.near_plane, .5f, 1e-6f);
    assert_float_equal(pose.far_plane, 250.f, 1e-6f);
    assert_int_equal(sulfur_scene_instance_camera_pose(first, occ_b, 1.5f, &pose), SULFUR_STATUS_SUCCESS);
    assert_float_equal(pose.vertical_fov, 1.2f, 1e-6f);
    assert_int_equal(sulfur_scene_instance_camera_pose(second, occ_a, 1.5f, &pose), SULFUR_STATUS_SUCCESS);
    assert_float_equal(pose.vertical_fov, .8f, 1e-6f);

    sulfur_scene_camera occ_edit = ortho;
    occ_edit.orthographic_size = (sulfur_vec2f){6.f, 3.f};
    occ_edit.orthographic_flip_x = true;
    assert_int_equal(sulfur_scene_instance_set_occurrence_camera(first, occ_b, &occ_edit), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_camera_pose(first, occ_b, 2.f, &pose), SULFUR_STATUS_SUCCESS);
    assert_true(pose.orthographic && pose.orthographic_flip_x && !pose.orthographic_flip_y);
    assert_float_equal(pose.orthographic_size.x, 6.f, 1e-6f);
    assert_float_equal(pose.orthographic_size.y, 3.f, 1e-6f);
    sulfur_mat4f projection;
    assert_int_equal(sulfur_scene_camera_projection(&pose, 2.f, &projection), SULFUR_STATUS_SUCCESS);
    assert_float_equal(projection.m[0], -1.f / 3.f, 1e-6f);
    assert_float_equal(projection.m[5], -2.f / 3.f, 1e-6f);

    uint32_t occ_c;
    assert_int_equal(sulfur_scene_instance_instantiate(first, def_cam, UINT32_MAX, &occ_c), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_camera(first, cam_id, &current), SULFUR_STATUS_SUCCESS);
    assert_float_equal(current->vertical_fov, 1.2f, 1e-6f);
    assert_int_equal(sulfur_scene_instance_get_occurrence_camera(first, occ_b, &current), SULFUR_STATUS_SUCCESS);
    assert_true(current->orthographic && current->orthographic_flip_x);

    assert_int_equal(sulfur_scene_instance_set_occurrence_camera(first, occ_b, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_occurrence_camera(first, occ_b, &current), SULFUR_STATUS_SUCCESS);
    assert_false(current->orthographic);
    assert_float_equal(current->vertical_fov, 1.2f, 1e-6f);

    sulfur_scene_instance_reset(first);
    assert_int_equal(sulfur_scene_instance_get_camera(first, cam_id, &current), SULFUR_STATUS_SUCCESS);
    assert_float_equal(current->vertical_fov, .8f, 1e-6f);

    sulfur_scene_instance_destroy(second);
    sulfur_scene_instance_destroy(first);
    sulfur_scene_destroy(scene);
}

/* A 4 x 4 floor in the XZ plane at y = 0, facing +Y, and a small block above it. */
static void decal_scene(sulfur_scene **scene, sulfur_scene_instance **instance, uint32_t *floor, uint32_t *block)
{
    static const sulfur_vec3f positions[] = {{-2, 0, -2}, {-2, 0, 2}, {2, 0, 2}, {2, 0, -2}};
    static const uint32_t indices[] = {0, 1, 2, 0, 2, 3};
    static const sulfur_mesh_section section = {.topology = SULFUR_MESH_TRIANGLES, .index_count = 6};
    static const sulfur_mesh_material material = {0};
    const sulfur_scene_mesh mesh = {.geometry = {.positions = positions, .vertex_count = 4, .indices = indices,
        .index_count = 6, .sections = &section, .section_count = 1, .materials = &material, .material_count = 1}};
    uint32_t mesh_id;
    assert_int_equal(sulfur_scene_create(NULL, scene), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_mesh(*scene, &mesh, &mesh_id), SULFUR_STATUS_SUCCESS);
    sulfur_scene_node node = sulfur_scene_node_default();
    node.mesh = mesh_id;
    assert_int_equal(sulfur_scene_add_node(*scene, &node, floor), SULFUR_STATUS_SUCCESS);
    node.local = sulfur_transform_compose_f32(sulfur_transform_translation_f32((sulfur_vec3f){0, .5f, 0}),
        sulfur_transform_scale_f32((sulfur_vec3f){.1f, 1, .1f}));
    assert_int_equal(sulfur_scene_add_node(*scene, &node, block), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(sulfur_scene_get_asset(*scene), instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(*instance), SULFUR_STATUS_SUCCESS);
}

static void decal_extent(const sulfur_mesh_asset *geometry, sulfur_vec3d origin, sulfur_vec3d *min, sulfur_vec3d *max)
{
    *min = (sulfur_vec3d){INFINITY, INFINITY, INFINITY};
    *max = (sulfur_vec3d){-INFINITY, -INFINITY, -INFINITY};
    for (uint32_t i = 0; i < geometry->vertex_count; ++i) {
        const sulfur_vec3f p = geometry->positions[i];
        *min = (sulfur_vec3d){fmin(min->x, origin.x + p.x), fmin(min->y, origin.y + p.y), fmin(min->z, origin.z + p.z)};
        *max = (sulfur_vec3d){fmax(max->x, origin.x + p.x), fmax(max->y, origin.y + p.y), fmax(max->z, origin.z + p.z)};
    }
}

static void test_decals(void **state)
{
    (void)state;
    sulfur_scene *scene;
    sulfur_scene_instance *instance;
    uint32_t floor, block;
    decal_scene(&scene, &instance, &floor, &block);
    /* Projecting straight down: local -Z onto scene -Y is a quarter turn about -X. */
    const sulfur_quatd down = {-sqrt(.5), 0, 0, sqrt(.5)};
    sulfur_scene_decal_description description = sulfur_scene_decal_default();
    description.rotation = down;
    description.position = (sulfur_vec3d){.5, .2, .25};
    description.width = 1;
    description.height = .5;
    description.receiver_exclude = 2;
    assert_int_equal(sulfur_scene_instance_set_decal_layers(instance, block, 2), SULFUR_STATUS_SUCCESS);
    uint64_t layers = 0;
    assert_int_equal(sulfur_scene_instance_get_decal_layers(instance, floor, &layers), SULFUR_STATUS_SUCCESS);
    assert_int_equal(layers, 1);
    sulfur_scene_decal *decal, *other;
    assert_int_equal(sulfur_scene_decal_create(instance, UINT32_MAX, &description, &decal), SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_asset *geometry;
    sulfur_vec3d origin, min, max;
    uint64_t revision, next;
    assert_int_equal(sulfur_scene_decal_geometry(decal, &geometry, &origin, &revision), SULFUR_STATUS_SUCCESS);
    /* The box clips the floor to a 1 x 0.5 patch centred under the decal. */
    assert_int_equal(geometry->section_count, 1);
    assert_int_equal(geometry->materials[0].coverage, SULFUR_COVERAGE_BLENDED);
    assert_true(geometry->index_count >= 6);
    decal_extent(geometry, origin, &min, &max);
    assert_double_equal(min.x, 0, 1e-5);
    assert_double_equal(max.x, 1, 1e-5);
    assert_double_equal(min.z, 0, 1e-5);
    assert_double_equal(max.z, .5, 1e-5);
    assert_double_equal(max.y, 0, 1e-6);
    for (uint32_t i = 0; i < geometry->vertex_count; ++i) {
        const sulfur_vec3f p = geometry->positions[i];
        const sulfur_vec2f uv = geometry->texcoords[i];
        assert_float_equal(uv.x, origin.x + p.x - 0, 1e-5);
        assert_float_equal(uv.y, 2 * (origin.z + p.z), 1e-5);
        assert_float_equal(geometry->colors[i].w, 1, 1e-6);
        assert_float_equal(geometry->normals[i].y, 1, 1e-6);
    }
    assert_int_equal(sulfur_scene_decal_geometry(decal, &geometry, &origin, &next), SULFUR_STATUS_SUCCESS);
    assert_int_equal(next, revision);

    /* Including only the block's layer projects onto the block alone. */
    description.receiver_exclude = 0;
    description.receiver_include = 2;
    assert_int_equal(sulfur_scene_decal_configure(decal, &description), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_decal_geometry(decal, &geometry, &origin, &next), SULFUR_STATUS_SUCCESS);
    assert_true(next != revision);
    decal_extent(geometry, origin, &min, &max);
    assert_double_equal(min.y, .5, 1e-6);
    assert_double_equal(max.x, .2, 1e-5);
    assert_double_equal(max.z, .2, 1e-5);

    /* Distance fading: the floor lies 0.2 below a range of -0.5 .. 0.5, so 70 % through it. */
    description.receiver_include = UINT64_MAX;
    description.receiver_exclude = 2;
    description.distance_fade_start = .6;
    description.distance_fade_end = .8;
    description.color.w = .5f;
    assert_int_equal(sulfur_scene_decal_configure(decal, &description), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_decal_geometry(decal, &geometry, &origin, NULL), SULFUR_STATUS_SUCCESS);
    assert_true(geometry->vertex_count != 0);
    for (uint32_t i = 0; i < geometry->vertex_count; ++i) {
        assert_float_equal(geometry->colors[i].w, .25f, 1e-5);
    }

    /* Angle fading: a projector tilted 70 degrees from the surface normal sits within a 60 .. 80 fade. */
    description = sulfur_scene_decal_default();
    const double tilt = 70 * SULFUR_MATH_PI_F64 / 180;
    const double turn = tilt - SULFUR_MATH_PI_F64 / 2;
    description.rotation = (sulfur_quatd){sin(turn / 2), 0, 0, cos(turn / 2)};
    description.width = description.height = .5;
    description.near_distance = -2;
    description.far_distance = 2;
    description.receiver_exclude = 2;
    assert_int_equal(sulfur_scene_decal_configure(decal, &description), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_decal_geometry(decal, &geometry, &origin, NULL), SULFUR_STATUS_SUCCESS);
    assert_true(geometry->vertex_count != 0);
    for (uint32_t i = 0; i < geometry->vertex_count; ++i) {
        assert_float_equal(geometry->colors[i].w, .5f, 1e-4);
    }
    /* Surfaces facing away from the projector receive nothing. */
    description.rotation = (sulfur_quatd){sqrt(.5), 0, 0, sqrt(.5)};
    assert_int_equal(sulfur_scene_decal_configure(decal, &description), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_decal_geometry(decal, &geometry, &origin, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(geometry->index_count, 0);

    /* A perspective decal covers its width and height at the far distance. */
    description = sulfur_scene_decal_default();
    description.projection = SULFUR_SCENE_DECAL_PERSPECTIVE;
    description.rotation = down;
    description.position = (sulfur_vec3d){0, 2, 0};
    description.width = 2;
    description.height = 1;
    description.near_distance = .5;
    description.far_distance = 4;
    description.receiver_exclude = 2;
    assert_int_equal(sulfur_scene_decal_configure(decal, &description), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_decal_geometry(decal, &geometry, &origin, NULL), SULFUR_STATUS_SUCCESS);
    decal_extent(geometry, origin, &min, &max);
    assert_double_equal(max.x - min.x, 1, 1e-5);
    assert_double_equal(max.z - min.z, .5, 1e-5);
    description.near_distance = 0;
    assert_int_equal(sulfur_scene_decal_configure(decal, &description), SULFUR_STATUS_INVALID_ARGUMENT);

    /* Decals attached to an occurrence follow it after the instance is evaluated. */
    description = sulfur_scene_decal_default();
    description.rotation = down;
    description.position = (sulfur_vec3d){0, -.3, 0};
    description.order = -1;
    description.receiver_exclude = 2;
    assert_int_equal(sulfur_scene_decal_create(instance, block, &description, &other), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_decal_order(other), -1);
    assert_int_equal(sulfur_scene_decal_occurrence(other), block);
    assert_true(sulfur_scene_decal_sequence(other) > sulfur_scene_decal_sequence(decal));
    assert_ptr_equal(sulfur_scene_instance_next_decal(instance, NULL), decal);
    assert_ptr_equal(sulfur_scene_instance_next_decal(instance, decal), other);
    assert_int_equal(sulfur_scene_decal_geometry(other, &geometry, &origin, NULL), SULFUR_STATUS_SUCCESS);
    decal_extent(geometry, origin, &min, &max);
    assert_double_equal(min.x, -.05, 1e-5);
    assert_double_equal(max.x, .05, 1e-5);
    assert_int_equal(sulfur_scene_instance_set_local(instance, block,
        sulfur_transform_compose_f32(sulfur_transform_translation_f32((sulfur_vec3f){1, .5f, -1}),
            sulfur_transform_scale_f32((sulfur_vec3f){.1f, 1, .1f}))), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_decal_geometry(other, &geometry, &origin, NULL), SULFUR_STATUS_SUCCESS);
    decal_extent(geometry, origin, &min, &max);
    assert_double_equal(min.x, .95, 1e-5);
    assert_double_equal(max.z, -.95, 1e-5);

    const uint64_t decals = sulfur_scene_instance_decal_revision(instance);
    sulfur_scene_decal_set_active(other, false);
    assert_false(sulfur_scene_decal_is_active(other));
    assert_true(sulfur_scene_instance_decal_revision(instance) != decals);
    assert_int_equal(sulfur_scene_decal_geometry(other, &geometry, &origin, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(geometry->index_count, 0);
    sulfur_scene_decal_destroy(decal);
    assert_ptr_equal(sulfur_scene_instance_next_decal(instance, NULL), other);
    assert_int_equal(sulfur_scene_decal_create(instance, 99, &description, &decal), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(decal);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);
}

static void test_particle_lifecycle(void **state)
{
    (void)state;
    sulfur_scene *scene;
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_create(NULL, &scene), SULFUR_STATUS_SUCCESS);
    sulfur_scene_node node = sulfur_scene_node_default();
    uint32_t parent, child;
    node.local = sulfur_transform_translation_f32((sulfur_vec3f){2,0,0});
    assert_int_equal(sulfur_scene_add_node(scene, &node, &parent), SULFUR_STATUS_SUCCESS);
    node.local = sulfur_transform_translation_f32((sulfur_vec3f){1,0,0});
    assert_int_equal(sulfur_scene_add_occurrence(scene, &node, parent, &child), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(sulfur_scene_get_asset(scene), &instance), SULFUR_STATUS_SUCCESS);

    sulfur_scene_particle_key keys[] = {{0,1,{1,.5f,0,1}}, {1,3,{0,.5f,1,0}}};
    sulfur_scene_particle_emitter_description description = sulfur_scene_particle_emitter_default();
    description.max_particles = 3;
    description.seeded = true;
    description.seed = 0;
    description.lifetime = 2;
    description.emission_rate = 4;
    description.velocity.x = 2;
    description.gravity.y = -2;
    description.acceleration.z = 4;
    description.angular_velocity = 2;
    description.size = 2;
    description.rotation = .25;
    description.keys = keys;
    description.key_count = 2;
    sulfur_scene_particle_emitter *local, *world;
    assert_int_equal(sulfur_scene_particle_emitter_create(instance, child, &description, &local), SULFUR_STATUS_SUCCESS);
    description.space = SULFUR_SCENE_PARTICLE_WORLD;
    assert_int_equal(sulfur_scene_particle_emitter_create(instance, child, &description, &world), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(sulfur_scene_instance_next_particle_emitter(instance, NULL), world);
    assert_ptr_equal(sulfur_scene_instance_next_particle_emitter(instance, world), local);
    keys[1].time = 0;
    assert_int_equal(sulfur_scene_particle_emitter_configure(world, &description), SULFUR_STATUS_INVALID_ARGUMENT);

    uint32_t emitted = 0;
    assert_int_equal(sulfur_scene_particle_emitter_emit(local, 1, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_particle_emitter_emit(world, 4, &emitted), SULFUR_STATUS_SUCCESS);
    assert_int_equal(emitted, 3);
    sulfur_scene_particle_emitter_pause(local);
    assert_int_equal(sulfur_scene_instance_set_local(instance, parent,
        sulfur_transform_translation_f32((sulfur_vec3f){8,0,0})), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update_at(instance, 14), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_advance_particles(instance, .5), SULFUR_STATUS_SUCCESS);
    sulfur_scene_particle_sample sample;
    assert_int_equal(sulfur_scene_particle_emitter_sample(world, 0, &sample), SULFUR_STATUS_SUCCESS);
    assert_true(sample.age == .5 && sample.lifetime == 2 && sample.rotation == 1.25 && sample.size == 3);
    assert_true(sample.placement.m[3] == 4 && sample.placement.m[7] == -.25 && sample.placement.m[11] == .5);
    assert_true(sample.velocity.x == 2 && sample.velocity.y == -1 && sample.velocity.z == 2);
    assert_true(sample.color.x == .75f && sample.color.y == .5f && sample.color.z == .25f && sample.color.w == .75f);
    assert_int_equal(sulfur_scene_particle_emitter_sample(local, 0, &sample), SULFUR_STATUS_SUCCESS);
    assert_true(sample.age == 0 && sample.placement.m[3] == 9);
    sulfur_scene_particle_emitter_resume(local);

    sulfur_scene_particle_emitter_start(world);
    assert_int_equal(sulfur_scene_instance_remove_occurrence(instance, parent), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_particle_emitter_occurrence(world), UINT32_MAX);
    assert_int_equal(sulfur_scene_particle_emitter_occurrence(local), UINT32_MAX);
    assert_int_equal(sulfur_scene_instance_advance_particles(instance, .25), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_particle_emitter_sample(local, 0, &sample), SULFUR_STATUS_SUCCESS);
    assert_true(sample.placement.m[3] == 9.5);
    assert_int_equal(sulfur_scene_instance_advance_particles(instance, 1.25), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_particle_emitter_count(world), 0);
    assert_int_equal(sulfur_scene_particle_emitter_count(local), 1);
    sulfur_scene_particle_emitter_restart(world);
    assert_int_equal(sulfur_scene_instance_advance_particles(instance, .5), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_particle_emitter_count(world), 2);
    sulfur_scene_particle_emitter_stop(world, false);
    assert_int_equal(sulfur_scene_instance_advance_particles(instance, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_particle_emitter_count(world), 2);
    sulfur_scene_particle_emitter_stop(world, true);
    assert_int_equal(sulfur_scene_particle_emitter_count(world), 0);

    sulfur_scene_particle_emitter_destroy(world);
    assert_ptr_equal(sulfur_scene_instance_next_particle_emitter(instance, NULL), local);
    sulfur_scene_instance_reset(instance);
    assert_int_equal(sulfur_scene_particle_emitter_count(local), 0);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);
}

static void test_particle_sampling_and_schedule(void **state)
{
    (void)state;
    sulfur_scene *scene;
    assert_int_equal(sulfur_scene_create(NULL, &scene), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_scene_get_asset(scene);
    sulfur_scene_instance *first, *second;
    assert_int_equal(sulfur_scene_instance_create(asset, &first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset, &second), SULFUR_STATUS_SUCCESS);
    sulfur_scene_particle_emitter_description description = sulfur_scene_particle_emitter_default();
    description.seeded = true;
    description.seed = 42;
    description.shape = SULFUR_SAMPLE_LINE;
    description.dimensions = (sulfur_vec3d){4,2,6};
    description.lifetime = .5;
    description.max_particles = 2;
    description.emission_rate = 8;
    sulfur_scene_particle_emitter *a, *b;
    assert_int_equal(sulfur_scene_particle_emitter_create(first, UINT32_MAX, &description, &a), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_particle_emitter_create(second, UINT32_MAX, &description, &b), SULFUR_STATUS_SUCCESS);
    sulfur_scene_particle_emitter_start(a);
    sulfur_scene_particle_emitter_start(b);
    assert_int_equal(sulfur_scene_instance_advance_particles(first, 1), SULFUR_STATUS_SUCCESS);
    for (unsigned i = 0; i < 8; ++i) {
        assert_int_equal(sulfur_scene_instance_advance_particles(second, .125), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_scene_particle_emitter_count(a), 2);
    assert_int_equal(sulfur_scene_particle_emitter_count(b), 2);
    for (unsigned i = 0; i < 2; ++i) {
        sulfur_scene_particle_sample left, right;
        assert_int_equal(sulfur_scene_particle_emitter_sample(a, i, &left), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_scene_particle_emitter_sample(b, i, &right), SULFUR_STATUS_SUCCESS);
        assert_true(left.age == .375 - i * .125 && left.age == right.age && left.placement.m[3] == right.placement.m[3]);
    }
    description.max_particles = 1;
    assert_int_equal(sulfur_scene_particle_emitter_configure(a, &description), SULFUR_STATUS_INVALID_ARGUMENT);

    description.max_particles = 32;
    description.lifetime = 2;
    description.lifetime_variation = .5;
    description.speed = 2;
    description.speed_variation = .5;
    description.angular_spread = .5;
    description.size = 1;
    description.size_variation = .25;
    for (sulfur_sample_shape shape = SULFUR_SAMPLE_POINT; shape <= SULFUR_SAMPLE_DISC; ++shape) {
        description.shape = shape;
        assert_int_equal(sulfur_scene_particle_emitter_configure(a, &description), SULFUR_STATUS_SUCCESS);
        sulfur_scene_particle_emitter_restart(a);
        assert_int_equal(sulfur_scene_particle_emitter_emit(a, 32, NULL), SULFUR_STATUS_SUCCESS);
        sulfur_scene_particle_sample seed_sample;
        assert_int_equal(sulfur_scene_particle_emitter_sample(a, 0, &seed_sample), SULFUR_STATUS_SUCCESS);
        for (unsigned i = 0; i < 32; ++i) {
            sulfur_scene_particle_sample sample;
            assert_int_equal(sulfur_scene_particle_emitter_sample(a, i, &sample), SULFUR_STATUS_SUCCESS);
            const double x = sample.placement.m[3], y = sample.placement.m[7], z = sample.placement.m[11];
            const double speed = sulfur_vec3d_length(sample.velocity);
            assert_true(sample.lifetime >= 1.5 && sample.lifetime <= 2.5 && sample.size >= .75 && sample.size <= 1.25);
            assert_true(speed >= 1.5 && speed <= 2.5 && sample.velocity.y / speed >= cos(.5) - 1e-12);
            switch (shape) {
                case SULFUR_SAMPLE_POINT: assert_true(x == 0 && y == 0 && z == 0); break;
                case SULFUR_SAMPLE_LINE: assert_true(fabs(x) <= 2 && y == 0 && z == 0); break;
                case SULFUR_SAMPLE_BOX: assert_true(fabs(x) <= 2 && fabs(y) <= 1 && fabs(z) <= 3); break;
                case SULFUR_SAMPLE_SPHERE: assert_true(x*x + y*y + z*z <= 16); break;
                case SULFUR_SAMPLE_CONE: assert_true(y >= 0 && y <= 2 && hypot(x,z) <= 2*y); break;
                case SULFUR_SAMPLE_DISC: assert_true(y == 0 && hypot(x,z) <= 4); break;
            }
        }
        sulfur_scene_particle_emitter_restart(a);
        assert_int_equal(sulfur_scene_particle_emitter_emit(a, 32, NULL), SULFUR_STATUS_SUCCESS);
        sulfur_scene_particle_sample replay;
        assert_int_equal(sulfur_scene_particle_emitter_sample(a, 0, &replay), SULFUR_STATUS_SUCCESS);
        assert_true(seed_sample.lifetime == replay.lifetime && seed_sample.velocity.x == replay.velocity.x &&
            seed_sample.placement.m[3] == replay.placement.m[3]);
    }
    assert_int_equal(sulfur_scene_instance_advance_particles(first, -1), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_scene_particle_emitter_stop(a, true);
    description.max_particles = 0;
    assert_int_equal(sulfur_scene_particle_emitter_configure(a, &description), SULFUR_STATUS_SUCCESS);
    sulfur_scene_particle_emitter_start(a);
    assert_int_equal(sulfur_scene_particle_emitter_emit(a, 1, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_advance_particles(first, 1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_particle_emitter_count(a), 0);
    sulfur_scene_instance_destroy(second);
    sulfur_scene_instance_destroy(first);
    sulfur_scene_destroy(scene);
}

static sulfur_scene_particle_sample particle_sample_at(const sulfur_scene_particle_emitter *emitter, uint32_t index)
{
    sulfur_scene_particle_sample sample;
    assert_int_equal(sulfur_scene_particle_emitter_sample(emitter, index, &sample), SULFUR_STATUS_SUCCESS);
    return sample;
}

static void test_particle_velocity_acceleration(void **state)
{
    (void)state;
    sulfur_scene *scene;
    assert_int_equal(sulfur_scene_create(NULL, &scene), SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(sulfur_scene_get_asset(scene), &instance), SULFUR_STATUS_SUCCESS);
    sulfur_scene_particle_emitter_description description = sulfur_scene_particle_emitter_default();
    description.seeded = true;
    description.seed = 3;
    description.lifetime = 10;
    description.direction = (sulfur_vec3d){1,0,0};
    description.speed = 2;
    description.step = 1. / 600;
    description.velocity_acceleration = 1;
    sulfur_scene_particle_emitter *faster, *slower, *combined, *resting;
    assert_int_equal(sulfur_scene_particle_emitter_create(instance, UINT32_MAX, &description, &faster),
        SULFUR_STATUS_SUCCESS);
    description.velocity_acceleration = -1;
    assert_int_equal(sulfur_scene_particle_emitter_create(instance, UINT32_MAX, &description, &slower),
        SULFUR_STATUS_SUCCESS);
    description.velocity_acceleration = 1;
    description.damping = .5;
    assert_int_equal(sulfur_scene_particle_emitter_create(instance, UINT32_MAX, &description, &combined),
        SULFUR_STATUS_SUCCESS);
    description.damping = 0;
    description.speed = 0;
    sulfur_scene_particle_emitter *invalid = NULL;
    description.presentation.soft_min_distance = .5;
    description.presentation.soft_max_distance = .25;
    assert_int_equal(sulfur_scene_particle_emitter_create(instance, UINT32_MAX, &description, &invalid),
        SULFUR_STATUS_INVALID_ARGUMENT);
    description.presentation.soft_min_distance = 0;
    description.presentation.soft_max_distance = .5;
    assert_int_equal(sulfur_scene_particle_emitter_create(instance, UINT32_MAX, &description, &resting),
        SULFUR_STATUS_SUCCESS);
    assert_float_equal(sulfur_scene_particle_emitter_presentation(resting).soft_max_distance, .5, 0);
    sulfur_scene_particle_emitter *emitters[] = {faster, slower, combined, resting};
    for (size_t i = 0; i < 4; ++i) {
        assert_int_equal(sulfur_scene_particle_emitter_emit(emitters[i], 1, NULL), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_scene_instance_advance_particles(instance, 1), SULFUR_STATUS_SUCCESS);
    sulfur_scene_particle_sample sample = particle_sample_at(faster, 0);
    assert_float_equal(sample.velocity.x, 3, 1e-9);
    assert_float_equal(sample.placement.m[3], 2 + .5 * 601. / 600, 1e-9);
    sample = particle_sample_at(slower, 0);
    assert_float_equal(sample.velocity.x, 1, 1e-9);
    assert_float_equal(sample.placement.m[3], 2 - .5 * 601. / 600, 1e-9);
    sample = particle_sample_at(combined, 0);
    assert_float_equal(sample.velocity.x, 2.5, 1e-9);
    sample = particle_sample_at(resting, 0);
    assert_true(sample.velocity.x == 0 && sample.velocity.y == 0 && sample.velocity.z == 0);
    assert_true(sample.placement.m[3] == 0);
    assert_int_equal(sulfur_scene_instance_advance_particles(instance, 2), SULFUR_STATUS_SUCCESS);
    sample = particle_sample_at(slower, 0);
    assert_true(sample.velocity.x == 0);
    assert_float_equal(sample.placement.m[3], 2, 1e-2);
    const double stopped = sample.placement.m[3];
    assert_int_equal(sulfur_scene_instance_advance_particles(instance, 1), SULFUR_STATUS_SUCCESS);
    sample = particle_sample_at(slower, 0);
    assert_true(sample.velocity.x == 0 && sample.placement.m[3] == stopped);
    description.velocity_acceleration_variation = -1;
    assert_int_equal(sulfur_scene_particle_emitter_configure(faster, &description), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);
}

static void test_particle_damping_and_curves(void **state)
{
    (void)state;
    sulfur_scene *scene;
    assert_int_equal(sulfur_scene_create(NULL, &scene), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_scene_get_asset(scene);
    sulfur_scene_instance *whole, *pieces;
    assert_int_equal(sulfur_scene_instance_create(asset, &whole), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset, &pieces), SULFUR_STATUS_SUCCESS);
    sulfur_scene_particle_emitter_description description = sulfur_scene_particle_emitter_default();
    description.seeded = true;
    description.seed = 7;
    description.max_particles = 16;
    description.lifetime = 4;
    description.direction = (sulfur_vec3d){1,0,0};
    description.speed = 2;
    description.damping = 1;
    description.angular_velocity = 3;
    description.angular_damping = 2;
    description.step = 1. / 600;
    sulfur_scene_particle_emitter *a, *b;
    assert_int_equal(sulfur_scene_particle_emitter_create(whole, UINT32_MAX, &description, &a), SULFUR_STATUS_SUCCESS);
    description.gravity.y = -9.8;
    description.damping_variation = .5;
    description.angular_damping_variation = .5;
    description.step = 1. / 60;
    assert_int_equal(sulfur_scene_particle_emitter_create(pieces, UINT32_MAX, &description, &b), SULFUR_STATUS_SUCCESS);
    sulfur_scene_particle_emitter *c;
    assert_int_equal(sulfur_scene_particle_emitter_create(whole, UINT32_MAX, &description, &c), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_particle_emitter_emit(a, 1, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_particle_emitter_emit(b, 4, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_particle_emitter_emit(c, 4, NULL), SULFUR_STATUS_SUCCESS);

    assert_int_equal(sulfur_scene_instance_advance_particles(whole, 1), SULFUR_STATUS_SUCCESS);
    sulfur_scene_particle_sample sample = particle_sample_at(a, 0);
    assert_float_equal(sulfur_vec3d_length(sample.velocity), 1, 1e-9);
    assert_float_equal(sample.placement.m[3], 2 - .5 * 601. / 600, 1e-9);
    assert_float_equal(sample.rotation, 3 - 1. * 601. / 600, 1e-9);
    const double frames[] = {.013, .05, .1, .0007, .2, .3, .3363};
    for (size_t i = 0; i < sizeof(frames) / sizeof(*frames); ++i) {
        assert_int_equal(sulfur_scene_instance_advance_particles(pieces, frames[i]), SULFUR_STATUS_SUCCESS);
    }
    for (uint32_t i = 0; i < 4; ++i) {
        const sulfur_scene_particle_sample left = particle_sample_at(b, i), right = particle_sample_at(c, i);
        assert_float_equal(left.age, 1, 1e-12);
        assert_float_equal(left.placement.m[3], right.placement.m[3], 1e-9);
        assert_float_equal(left.placement.m[7], right.placement.m[7], 1e-9);
        assert_float_equal(left.velocity.y, right.velocity.y, 1e-9);
        assert_float_equal(left.rotation, right.rotation, 1e-9);
        assert_true(left.placement.m[7] < 0 && left.velocity.y < 0);
    }
    assert_int_equal(sulfur_scene_instance_advance_particles(whole, 1.5), SULFUR_STATUS_SUCCESS);
    sample = particle_sample_at(a, 0);
    assert_true(sample.velocity.x == 0 && sample.velocity.y == 0 && sample.velocity.z == 0);
    const double rest = sample.placement.m[3], spin = sample.rotation;
    assert_float_equal(rest, 2, 1e-2);
    assert_float_equal(spin, 2.25, 1e-2);
    assert_int_equal(sulfur_scene_instance_advance_particles(whole, .5), SULFUR_STATUS_SUCCESS);
    sample = particle_sample_at(a, 0);
    assert_true(sample.placement.m[3] == rest && sample.rotation == spin);

    description = sulfur_scene_particle_emitter_default();
    description.direction = (sulfur_vec3d){1,0,0};
    description.speed = 2;
    description.angular_velocity = 1;
    const sulfur_scene_particle_curve_point size[] = {
        {0, {1,0,0,0}, {0}, {0}, SULFUR_SCENE_PARTICLE_CONSTANT},
        {.2f, {2,0,0,0}, {0}, {0}, SULFUR_SCENE_PARTICLE_LINEAR},
        {.4f, {4,0,0,0}, {0}, {0}, SULFUR_SCENE_PARTICLE_SMOOTH},
        {.6f, {0,0,0,0}, {0}, {10,0,0,0}, SULFUR_SCENE_PARTICLE_CUBIC},
        {.8f, {1,0,0,0}, {0}, {0}, SULFUR_SCENE_PARTICLE_LINEAR},
        {1, {3,0,0,0}, {0}, {0}, SULFUR_SCENE_PARTICLE_LINEAR},
    };
    const sulfur_scene_particle_curve_point color[] = {
        {0, {1,1,0,1}, {0}, {0}, SULFUR_SCENE_PARTICLE_LINEAR},
        {.5f, {1,.5f,0,1}, {0}, {0}, SULFUR_SCENE_PARTICLE_LINEAR},
        {.75f, {1,0,0,.5f}, {0}, {0}, SULFUR_SCENE_PARTICLE_LINEAR},
        {1, {1,0,0,0}, {0}, {0}, SULFUR_SCENE_PARTICLE_LINEAR},
    };
    const sulfur_scene_particle_curve_point velocity[] = {
        {0, {1,0,0,0}, {0}, {0}, SULFUR_SCENE_PARTICLE_CONSTANT},
        {.5f, {0,0,0,0}, {0}, {0}, SULFUR_SCENE_PARTICLE_CONSTANT},
    };
    const sulfur_scene_particle_curve_point angular[] = {
        {0, {2,0,0,0}, {0}, {0}, SULFUR_SCENE_PARTICLE_CONSTANT},
        {.5f, {-1,0,0,0}, {0}, {0}, SULFUR_SCENE_PARTICLE_CONSTANT},
    };
    description.size_curve = (sulfur_scene_particle_curve){size, 6};
    description.color_curve = (sulfur_scene_particle_curve){color, 4};
    description.velocity_curve = (sulfur_scene_particle_curve){velocity, 2};
    description.angular_velocity_curve = (sulfur_scene_particle_curve){angular, 2};
    description.step = .05;
    sulfur_scene_particle_emitter *curved;
    assert_int_equal(sulfur_scene_particle_emitter_create(pieces, UINT32_MAX, &description, &curved), SULFUR_STATUS_SUCCESS);
    sulfur_scene_particle_emitter_destroy(b);
    assert_int_equal(sulfur_scene_particle_emitter_emit(curved, 1, NULL), SULFUR_STATUS_SUCCESS);
    const struct { double age, size, green, alpha; } expected[] = {
        {.1, 1, .9, 1}, {.2, 3, .7, 1}, {.2, 2, .5, 1}, {.2, .75, .1, .6}, {.2, 2, 0, .2},
    };
    for (size_t i = 0; i < sizeof(expected) / sizeof(*expected); ++i) {
        assert_int_equal(sulfur_scene_instance_advance_particles(pieces, expected[i].age), SULFUR_STATUS_SUCCESS);
        sample = particle_sample_at(curved, 0);
        assert_float_equal(sample.size, expected[i].size, 1e-5);
        assert_float_equal(sample.color.y, expected[i].green, 1e-5);
        assert_float_equal(sample.color.w, expected[i].alpha, 1e-5);
    }
    assert_float_equal(sample.placement.m[3], .9, 1e-9);
    assert_float_equal(sample.velocity.x, 0, 1e-12);
    assert_float_equal(sample.rotation, .45, 1e-9);
    description.size_curve.count = 7;
    assert_int_equal(sulfur_scene_particle_emitter_configure(curved, &description), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_scene_particle_curve_point broken[] = {{.5f, {1,0,0,0}, {0}, {0}, SULFUR_SCENE_PARTICLE_LINEAR},
        {.5f, {1,0,0,0}, {0}, {0}, SULFUR_SCENE_PARTICLE_LINEAR}};
    description.size_curve = (sulfur_scene_particle_curve){broken, 2};
    assert_int_equal(sulfur_scene_particle_emitter_configure(curved, &description), SULFUR_STATUS_INVALID_ARGUMENT);
    broken[1].time = 1;
    broken[1].value.x = -1;
    assert_int_equal(sulfur_scene_particle_emitter_configure(curved, &description), SULFUR_STATUS_INVALID_ARGUMENT);
    description.size_curve = (sulfur_scene_particle_curve){0};
    description.damping = -1;
    assert_int_equal(sulfur_scene_particle_emitter_configure(curved, &description), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_scene_instance_destroy(pieces);
    sulfur_scene_instance_destroy(whole);
    sulfur_scene_destroy(scene);
}

static void test_particle_retirement_and_timing(void **state)
{
    (void)state;
    sulfur_scene *scene;
    assert_int_equal(sulfur_scene_create(NULL, &scene), SULFUR_STATUS_SUCCESS);
    sulfur_scene_node node = sulfur_scene_node_default();
    uint32_t brick, coin;
    node.local = sulfur_transform_translation_f32((sulfur_vec3f){3,0,0});
    assert_int_equal(sulfur_scene_add_node(scene, &node, &brick), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_node(scene, &node, &coin), SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *instance, *other;
    assert_int_equal(sulfur_scene_instance_create(sulfur_scene_get_asset(scene), &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(sulfur_scene_get_asset(scene), &other), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(other), SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_scene_instance_particles_pending(instance));

    sulfur_scene_particle_emitter_description description = sulfur_scene_particle_emitter_default();
    description.seeded = true;
    description.seed = 99;
    description.space = SULFUR_SCENE_PARTICLE_LOCAL;
    description.max_particles = 5;
    description.lifetime = 1;
    description.burst = 5;
    description.warmup = .1;
    description.time_scale = 1.25;
    description.speed = 5;
    description.speed_variation = 1;
    description.angular_spread = .7;
    description.planar = true;
    description.direction = (sulfur_vec3d){0,10,0};
    description.shape = SULFUR_SAMPLE_SPHERE;
    description.dimensions.x = .6;
    description.gravity.y = -9.8;
    description.damping = 1.5;
    description.damping_variation = .5;
    description.rotation_variation = 1;
    description.angular_velocity_variation = 2;
    sulfur_scene_particle_emitter *debris;
    assert_int_equal(sulfur_scene_particle_emitter_create(instance, brick, &description, &debris), SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_scene_instance_particles_pending(instance));
    sulfur_scene_particle_emitter_restart(debris);
    assert_true(sulfur_scene_instance_particles_pending(instance));
    assert_int_equal(sulfur_scene_instance_advance_particles(instance, 0), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_particle_emitter_count(debris), 5);
    for (uint32_t i = 0; i < 5; ++i) {
        const sulfur_scene_particle_sample sample = particle_sample_at(debris, i);
        assert_float_equal(sample.age, .125, 1e-12);
        assert_true(sample.placement.m[11] == 0 && sample.velocity.z == 0);
        assert_true(fabs(sample.rotation) <= 1.25 + 1e-12);
    }
    assert_true(sulfur_scene_particle_emitter_visible(debris));
    assert_int_equal(sulfur_scene_instance_set_hidden(instance, brick, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance), SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_scene_particle_emitter_visible(debris));
    description.space = SULFUR_SCENE_PARTICLE_WORLD;
    assert_int_equal(sulfur_scene_particle_emitter_configure(debris, &description), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_scene_particle_emitter_visible(debris));

    description.space = SULFUR_SCENE_PARTICLE_LOCAL;
    assert_int_equal(sulfur_scene_particle_emitter_configure(debris, &description), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_particle_sample before = particle_sample_at(debris, 0);
    sulfur_scene_particle_emitter_retire(debris);
    assert_ptr_equal(sulfur_scene_instance_next_particle_emitter(instance, NULL), debris);
    assert_int_equal(sulfur_scene_particle_emitter_occurrence(debris), UINT32_MAX);
    assert_true(sulfur_scene_particle_emitter_visible(debris));
    assert_int_equal(sulfur_scene_instance_remove_occurrence(instance, brick), SULFUR_STATUS_SUCCESS);
    assert_true(particle_sample_at(debris, 0).placement.m[3] == before.placement.m[3]);
    assert_int_equal(sulfur_scene_instance_advance_particles(instance, .2), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_particle_emitter_count(debris), 5);
    const sulfur_scene_particle_sample after = particle_sample_at(debris, 0);
    assert_float_equal(after.age, .375, 1e-12);
    assert_true(after.placement.m[7] != before.placement.m[7]);
    assert_true(sulfur_scene_instance_particles_pending(instance));
    assert_int_equal(sulfur_scene_instance_advance_particles(instance, .6), SULFUR_STATUS_SUCCESS);
    assert_null(sulfur_scene_instance_next_particle_emitter(instance, NULL));
    assert_false(sulfur_scene_instance_particles_pending(instance));

    description = sulfur_scene_particle_emitter_default();
    description.seeded = true;
    description.seed = 5;
    description.max_particles = 64;
    description.emission_rate = 8;
    description.lifetime = 1;
    description.speed = 1;
    description.angular_spread = 3.14159;
    description.damping = .5;
    sulfur_scene_particle_emitter *stars, *reference, *idle;
    assert_int_equal(sulfur_scene_particle_emitter_create(instance, coin, &description, &stars), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_particle_emitter_create(other, coin, &description, &reference), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_particle_emitter_create(other, UINT32_MAX, &description, &idle), SULFUR_STATUS_SUCCESS);
    sulfur_scene_particle_emitter_retire(idle);
    assert_ptr_equal(sulfur_scene_instance_next_particle_emitter(other, NULL), reference);
    description.burst = 3;
    assert_int_equal(sulfur_scene_particle_emitter_create(other, coin, &description, &idle), SULFUR_STATUS_SUCCESS);
    sulfur_scene_particle_emitter_restart(idle);
    sulfur_scene_particle_emitter_retire(idle);
    assert_int_equal(sulfur_scene_instance_advance_particles(other, 0), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(sulfur_scene_instance_next_particle_emitter(other, NULL), idle);
    assert_int_equal(sulfur_scene_particle_emitter_count(idle), 3);
    assert_true(particle_sample_at(idle, 0).placement.m[3] == 3);
    assert_int_equal(sulfur_scene_instance_advance_particles(other, 1), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(sulfur_scene_instance_next_particle_emitter(other, NULL), reference);
    description.burst = 0;
    sulfur_scene_particle_emitter_start(stars);
    sulfur_scene_particle_emitter_start(reference);
    for (unsigned i = 0; i < 128; ++i) {
        assert_int_equal(sulfur_scene_instance_advance_particles(instance, 1. / 256), SULFUR_STATUS_SUCCESS);
        if (i == 30) {
            sulfur_scene_particle_emitter_pause(stars);
            for (unsigned j = 0; j < 50; ++j) {
                assert_int_equal(sulfur_scene_instance_advance_particles(instance, .1), SULFUR_STATUS_SUCCESS);
            }
            assert_false(sulfur_scene_instance_particles_pending(instance));
            sulfur_scene_particle_emitter_resume(stars);
        }
    }
    assert_int_equal(sulfur_scene_instance_advance_particles(other, .5), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_particle_emitter_count(stars), 4);
    assert_int_equal(sulfur_scene_particle_emitter_count(reference), 4);
    for (uint32_t i = 0; i < 4; ++i) {
        const sulfur_scene_particle_sample left = particle_sample_at(stars, i), right = particle_sample_at(reference, i);
        assert_float_equal(left.age, right.age, 1e-12);
        assert_float_equal(left.placement.m[3], right.placement.m[3], 1e-9);
        assert_float_equal(left.placement.m[7], right.placement.m[7], 1e-9);
        for (unsigned j = 0; j < 3; ++j) {
            const sulfur_scene_particle_sample again = particle_sample_at(stars, i);
            assert_true(again.age == left.age && again.placement.m[3] == left.placement.m[3]);
        }
    }
    sulfur_scene_particle_emitter_stop(stars, false);
    assert_int_equal(sulfur_scene_instance_advance_particles(instance, .5), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_scene_particle_emitter_count(stars) > 0 && sulfur_scene_particle_emitter_count(stars) <= 4);
    assert_int_equal(sulfur_scene_instance_advance_particles(instance, .5), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_particle_emitter_count(stars), 0);
    sulfur_scene_particle_emitter_start(reference);
    sulfur_scene_particle_emitter_clear(reference);
    assert_int_equal(sulfur_scene_particle_emitter_count(reference), 0);
    assert_int_equal(sulfur_scene_instance_advance_particles(other, .5), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_particle_emitter_count(reference), 4);
    sulfur_scene_instance_destroy(other);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);
}

static void test_state_capture_restore(void **state)
{
    (void)state;
    sulfur_scene *scene, *other;
    assert_int_equal(sulfur_scene_create(NULL,&scene),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_camera authored = {.vertical_fov = 1, .near_plane = .5f, .far_plane = 90};
    uint32_t camera, first, second;
    assert_int_equal(sulfur_scene_add_camera(scene,&authored,&camera),SULFUR_STATUS_SUCCESS);
    sulfur_scene_node node = sulfur_scene_node_default();
    node.camera = camera;
    assert_int_equal(sulfur_scene_add_node(scene,&node,&first),SULFUR_STATUS_SUCCESS);
    node.camera = UINT32_MAX;
    assert_int_equal(sulfur_scene_add_node(scene,&node,&second),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_scene_get_asset(scene);
    sulfur_scene_instance *instance, *copy;
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(asset,&copy),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_visible(instance,second,false),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_local(instance,second,sulfur_transform_translation_f32((sulfur_vec3f){3,0,0})),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_bind(instance,SULFUR_SCENE_BIND_VIEWPOINT,first,true,2),SULFUR_STATUS_SUCCESS);
    sulfur_scene_camera edited = authored;
    edited.vertical_fov = .5f;
    assert_int_equal(sulfur_scene_instance_set_camera(instance,camera,&edited),SULFUR_STATUS_SUCCESS);

    sulfur_scene_state *captured, *loaded;
    assert_int_equal(sulfur_scene_state_create(&captured),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_capture_state(instance,captured),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_state_unsupported_count(captured),0);
    const void *bytes;
    size_t size;
    assert_int_equal(sulfur_scene_state_serialize(captured,&bytes,&size),SULFUR_STATUS_SUCCESS);
    unsigned char *damaged = malloc(size);
    assert_non_null(damaged);
    memcpy(damaged,bytes,size);
    damaged[size/2] ^= 1U;
    assert_int_equal(sulfur_scene_state_deserialize(damaged,size,&loaded),SULFUR_STATUS_INVALID_ARGUMENT);
    free(damaged);
    assert_int_equal(sulfur_scene_state_deserialize(bytes,size,&loaded),SULFUR_STATUS_SUCCESS);

    assert_int_equal(sulfur_scene_instance_restore_state(copy,loaded),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(copy),SULFUR_STATUS_SUCCESS);
    bool visible = true;
    assert_int_equal(sulfur_scene_instance_get_visible(copy,second,&visible),SULFUR_STATUS_SUCCESS);
    assert_false(visible);
    assert_int_equal(sulfur_scene_instance_binding(copy,SULFUR_SCENE_BIND_VIEWPOINT).occurrence,first);
    const sulfur_scene_camera *restored;
    assert_int_equal(sulfur_scene_instance_get_camera(copy,camera,&restored),SULFUR_STATUS_SUCCESS);
    assert_true(restored->vertical_fov == .5f);
    sulfur_mat4d world;
    assert_int_equal(sulfur_scene_instance_get_world_f64(copy,second,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_true(world.m[3] == 3. || world.m[12] == 3.);

    /* Restoring replaces later edits, and an incompatible instance is rejected unchanged. */
    assert_int_equal(sulfur_scene_instance_set_visible(instance,second,true),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_restore_state(instance,loaded),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_visible(instance,second,&visible),SULFUR_STATUS_SUCCESS);
    assert_false(visible);
    assert_int_equal(sulfur_scene_create(NULL,&other),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_add_node(other,&node,&first),SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *different;
    assert_int_equal(sulfur_scene_instance_create(sulfur_scene_get_asset(other),&different),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_restore_state(different,loaded),SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_scene_instance_update(different),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_visible(different,first,&visible),SULFUR_STATUS_SUCCESS);
    assert_true(visible);

    assert_int_equal(sulfur_scene_state_add_unsupported(loaded,"Example: opaque state"),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_state_serialize(loaded,&bytes,&size),SULFUR_STATUS_SUCCESS);
    sulfur_scene_state *again;
    assert_int_equal(sulfur_scene_state_deserialize(bytes,size,&again),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_state_unsupported_count(again),1);
    assert_string_equal(sulfur_scene_state_unsupported(again,0),"Example: opaque state");
    sulfur_scene_state_destroy(again);
    sulfur_scene_state_destroy(loaded);
    sulfur_scene_state_destroy(captured);
    sulfur_scene_instance_destroy(different);
    sulfur_scene_instance_destroy(copy);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(other);
    sulfur_scene_destroy(scene);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_decals), cmocka_unit_test(test_particle_lifecycle), cmocka_unit_test(test_particle_sampling_and_schedule),
        cmocka_unit_test(test_particle_damping_and_curves),
        cmocka_unit_test(test_particle_velocity_acceleration), cmocka_unit_test(test_particle_retirement_and_timing),
        cmocka_unit_test(test_camera_bindings), cmocka_unit_test(test_camera_overrides),
        cmocka_unit_test(test_navigation), cmocka_unit_test(test_runtime_hierarchy),
        cmocka_unit_test(test_runtime_state_inspection), cmocka_unit_test(test_state_capture_restore),
        cmocka_unit_test(test_subscene_publication), cmocka_unit_test(test_scoped_visibility), cmocka_unit_test(test_append_resources),
        cmocka_unit_test(test_region_crossings), cmocka_unit_test(test_constrained_scene_drag),
        cmocka_unit_test(test_camera_picking), cmocka_unit_test(test_spatial_drag_and_regions),
        cmocka_unit_test(test_shared_appearance), cmocka_unit_test(test_native_scene), cmocka_unit_test(test_definition_ownership),
        cmocka_unit_test(test_shared_hierarchy), cmocka_unit_test(test_definition_state), cmocka_unit_test(test_definition_copy),
        cmocka_unit_test(test_definition_resources), cmocka_unit_test(test_frames_and_precision),
        cmocka_unit_test(test_instance_convention),
#ifdef __linux__
        cmocka_unit_test(test_allocation_failure), cmocka_unit_test(test_failed_expansion),
        cmocka_unit_test(test_runtime_hierarchy_allocation_failure),
#endif
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
