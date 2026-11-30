#include <sulfur/format/x3d_static_scene.h>

#include <setjmp.h>
#include <stdarg.h>
#include <string.h>
#include <cmocka.h>

static void test_shared_static_scene(void **state)
{
    (void)state;
    static const char xml[] = "<?xml version='1.0'?>"
        "<!DOCTYPE X3D SYSTEM 'https://www.web3d.org/specifications/x3d-4.0.dtd'>"
        "<X3D profile='Interchange' version='4.0'><head><meta name='title' content='test'/></head><Scene>"
        "<DirectionalLight DEF='Key' intensity='0' ambientIntensity='.75' global='true'/>"
        "<Transform translation='1000000000000.25 1 0'><Shape DEF='Shared'><Appearance>"
        "<Material diffuseColor='.5 .6 .7' transparency='.4'/></Appearance><Box size='1 2 3'/></Shape></Transform>"
        "<Transform translation='2 0 0'><Shape USE='Shared'/></Transform>"
        "<Viewpoint position='0 0 7'/></Scene></X3D>";
    sulfur_x3d *document;
    sulfur_x3d_diagnostic diagnostic;
    assert_int_equal(sulfur_x3d_load_memory(xml,sizeof(xml)-1U,NULL,&diagnostic,&document),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_x3d_get_scene(document);
    assert_int_equal(asset->mesh_count,1U);
    assert_int_equal(asset->light_count,1U);
    assert_int_equal(asset->camera_count,1U);
    assert_int_equal(asset->node_count,6U);
    assert_int_equal(asset->lights[0].profile.ambient_mode,SULFUR_LIGHT_AMBIENT_INDEPENDENT);
    assert_float_equal(asset->lights[0].profile.ambient,.75f,1e-7f);
    assert_float_equal(asset->lights[0].intensity,0.f,0.f);
    assert_int_equal(asset->meshes[0].geometry.materials[0].coverage,SULFUR_COVERAGE_BLENDED);
    assert_float_equal(asset->meshes[0].geometry.materials[0].opacity,.6f,1e-7f);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(asset,&instance),SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(sulfur_scene_node_mesh(instance,2U),sulfur_scene_node_mesh(instance,4U));
    uint32_t first, second;
    assert_int_equal(sulfur_scene_get_occurrence_definition(asset,2U,&first),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_get_occurrence_definition(asset,4U,&second),SULFUR_STATUS_SUCCESS);
    assert_int_equal(first,second);
    sulfur_mat4d matrix;
    assert_int_equal(sulfur_scene_instance_get_world_f64(instance,2U,&matrix,NULL),SULFUR_STATUS_SUCCESS);
    assert_true(matrix.m[3] == 1000000000000.25);
    assert_true(matrix.m[7] == 1.);
    sulfur_scene_instance_destroy(instance);
    sulfur_x3d_destroy(document);
}

static void test_errors(void **state)
{
    (void)state;
    const struct {
        const char *xml;
        sulfur_status status;
    } cases[] = {
        {"<X3D><Scene><Script/></Scene></X3D>",SULFUR_STATUS_UNSUPPORTED},
        {"<X3D><Scene><Group USE='missing'/></Scene></X3D>",SULFUR_STATUS_INVALID_ARGUMENT},
        {"<X3D><Scene><Group DEF='A'><Group USE='A'/></Group></Scene></X3D>",SULFUR_STATUS_INVALID_ARGUMENT},
        {"<X3D><Scene><Shape><Box size='1 2'/></Shape></Scene></X3D>",SULFUR_STATUS_INVALID_ARGUMENT},
        {"<X3D><Scene><Shape><Box/><Sphere/></Shape></Scene></X3D>",SULFUR_STATUS_INVALID_ARGUMENT},
        {"<!DOCTYPE X3D [<!ENTITY a 't'>]><X3D><Scene/></X3D>",SULFUR_STATUS_UNSUPPORTED},
        {"<X3D><Scene></X3D>",SULFUR_STATUS_INVALID_ARGUMENT},
        {"<X3D/>",SULFUR_STATUS_INVALID_ARGUMENT},
    };
    for (size_t i = 0U; i < sizeof(cases)/sizeof(cases[0]); ++i) {
        sulfur_x3d *document;
        sulfur_x3d_diagnostic diagnostic;
        assert_int_equal(sulfur_x3d_load_memory(cases[i].xml,strlen(cases[i].xml),NULL,&diagnostic,&document),cases[i].status);
        assert_null(document);
        assert_true(diagnostic.line > 0U && diagnostic.column > 0U);
        assert_true(diagnostic.reason[0] != '\0');
    }
    static const char deep[] = "<X3D><Scene><Group><Group/></Group></Scene></X3D>";
    sulfur_x3d *document;
    assert_int_equal(sulfur_x3d_load_memory(deep,sizeof(deep)-1U,&(sulfur_x3d_limits){.max_depth=3U},NULL,&document),
        SULFUR_STATUS_INVALID_RANGE);
    assert_null(document);
}

int main(void)
{
    const struct CMUnitTest tests[] = {cmocka_unit_test(test_shared_static_scene),cmocka_unit_test(test_errors)};
    return cmocka_run_group_tests(tests,NULL,NULL);
}
