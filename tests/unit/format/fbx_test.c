#include <sulfur/animation.h>
#include <sulfur/format/model.h>
#include <sulfur/math/transform.h>

#include <setjmp.h>
#include <stdarg.h>
#include <cmocka.h>
#include <ufbx.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GALLERY "examples/graphics/fbx_gallery.fbx"
#define MOTION "examples/graphics/fbx_motion.fbx"

static void release_file(const void *data, void *user)
{
    (void)user;
    free((void *)data);
}

static sulfur_status resolve_texture(const char *path, size_t limit, void *user, sulfur_asset_resource *resource)
{
    (void)user;
    if (strcmp(path, "examples/graphics/png_sample.png") != 0) return SULFUR_STATUS_TRANSFER_FAILED;
    FILE *file = fopen("examples/graphics/png_sample.png", "rb");
    if (file == NULL) return SULFUR_STATUS_TRANSFER_FAILED;
    assert_int_equal(fseek(file, 0, SEEK_END), 0);
    const long bytes = ftell(file);
    assert_true(bytes > 0 && (size_t)bytes <= limit);
    assert_int_equal(fseek(file, 0, SEEK_SET), 0);
    uint8_t *pixels = malloc((size_t)bytes);
    assert_non_null(pixels);
    assert_int_equal(fread(pixels, 1, (size_t)bytes, file), bytes);
    assert_int_equal(fclose(file), 0);
    *resource = (sulfur_asset_resource){pixels, (size_t)bytes, release_file, NULL};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_fbx *load(const char *file, const sulfur_fbx_configuration *config)
{
    sulfur_fbx *asset = NULL;
    sulfur_fbx_diagnostic diagnostic;
    sulfur_fbx_configuration options;
    if (config == NULL) sulfur_fbx_configuration_default(&options);
    else options = *config;
    options.resolve = resolve_texture;
    sulfur_status status = sulfur_fbx_load_file(file, &options, &diagnostic, &asset);
    if (status != SULFUR_STATUS_SUCCESS) print_error("%s: %s (%d)\n", diagnostic.file, diagnostic.reason, status);
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
    return asset;
}

static uint32_t node_named(const sulfur_scene_asset *scene, const char *name)
{
    for (uint32_t i = 0; i < scene->node_count; ++i) {
        if (strcmp(scene->nodes[i].name, name) == 0) return i;
    }
    fail();
    return UINT32_MAX;
}

static uint32_t clip_named(const sulfur_scene_asset *scene, const char *name)
{
    for (uint32_t i = 0; i < scene->clip_count; ++i) {
        if (strcmp(scene->clips[i].name, name) == 0) return i;
    }
    fail();
    return UINT32_MAX;
}

static void test_binary_scene(void **state)
{
    (void)state;
    sulfur_fbx *asset = load(GALLERY, NULL);
    const sulfur_scene_asset *scene = sulfur_fbx_get_scene(asset);
    assert_int_equal(scene->mesh_count, 2);
    assert_int_equal(scene->clip_count, 2);
    assert_int_equal(scene->camera_count, 1);
    assert_int_equal(scene->light_count, 1);
    const uint32_t panel = node_named(scene, "Panel");
    const uint32_t left = node_named(scene, "BadgeLeft");
    const uint32_t right = node_named(scene, "BadgeRight");
    assert_int_equal(scene->nodes[left].mesh, scene->nodes[right].mesh);
    assert_int_not_equal(scene->nodes[left].materials[0], scene->nodes[right].materials[0]);
    const sulfur_scene_mesh *badge = &scene->meshes[scene->nodes[left].mesh];
    assert_int_equal(badge->geometry.index_count, 9);
    const sulfur_scene_mesh *mesh = &scene->meshes[scene->nodes[panel].mesh];
    assert_int_equal(mesh->geometry.section_count, 2);
    assert_int_equal(mesh->geometry.vertex_count, 8);
    assert_int_equal(mesh->geometry.image_count, 2);
    assert_non_null(mesh->geometry.images[0].image);
    assert_non_null(mesh->geometry.images[1].image);
    assert_non_null(mesh->skin);
    assert_int_equal(mesh->skin->joint_count, 2);
    assert_int_equal(mesh->morph_count, 1);
    assert_int_equal(mesh->morphs[0].shape_count, 2);
    sulfur_scene_instance *pose = NULL;
    assert_int_equal(sulfur_scene_instance_create(scene, &pose), SULFUR_STATUS_SUCCESS);
    sulfur_mat4f world, geometry;
    assert_int_equal(sulfur_scene_instance_get_node(pose, right, NULL, &world, &geometry), SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[3], 1.25f, 1e-5f);
    assert_float_equal(geometry.m[3], 1.15f, 1e-5f);
    assert_float_equal(world.m[5], 1.1f, 1e-5f);

    sulfur_vec3f first[8], second[8], normals[8];
    assert_int_equal(sulfur_scene_deform_cpu(pose, panel, first, normals, NULL, 8), SULFUR_STATUS_SUCCESS);
    const sulfur_animation_sample lift = {.clip = &scene->clips[clip_named(scene, "Lift")], .time = .5};
    assert_int_equal(sulfur_animation_apply(pose, &lift, NULL, 0.f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_deform_cpu(pose, panel, second, normals, NULL, 8), SULFUR_STATUS_SUCCESS);
    for (unsigned i = 0U; i < 8U; ++i) {
        const uint32_t point = mesh->control_points[i];
        const float shift = point == 3U || point == 4U ? 1.05f : point == 2U || point == 5U ? .325f : 0.f;
        assert_float_equal(second[i].y, first[i].y + shift, 1e-4f);
    }
    assert_int_equal(sulfur_scene_instance_set_morph(pose, panel, 0, .75f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_deform_cpu(pose, panel, second, normals, NULL, 8), SULFUR_STATUS_SUCCESS);
    for (unsigned i = 0U; i < 8U; ++i) {
        if (mesh->control_points[i] == 3U || mesh->control_points[i] == 4U) {
            assert_float_equal(second[i].y - first[i].y, .925f, 1e-4f);
        }
    }
    sulfur_scene_instance_destroy(pose);
    sulfur_fbx_destroy(asset);
}

static void test_motion_binding(void **state)
{
    (void)state;
    sulfur_fbx_configuration config;
    sulfur_fbx_configuration_default(&config);
    config.load_geometry = false;
    config.load_textures = false;
    sulfur_fbx *motion = load(MOTION, &config);
    const sulfur_scene_asset *source = sulfur_fbx_get_scene(motion);
    assert_int_equal(source->mesh_count, 0U);
    assert_int_equal(source->clip_count, 2U);
    sulfur_fbx *asset = load(GALLERY, NULL);
    const sulfur_scene_asset *scene = sulfur_fbx_get_scene(asset);
    const sulfur_animation_clip *clip = &source->clips[clip_named(source, "External lift")];
    uint32_t mapping[10];
    assert_true(source->node_count <= 10U);
    assert_int_equal(sulfur_animation_bind(source, clip, scene, NULL, mapping, source->node_count), SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *pose = NULL, *rest = NULL;
    assert_int_equal(sulfur_scene_instance_create(scene, &pose), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_create(scene, &rest), SULFUR_STATUS_SUCCESS);
    const uint32_t right = node_named(scene, "BadgeRight");
    uint32_t original = UINT32_MAX, current = UINT32_MAX;
    assert_int_equal(sulfur_scene_instance_get_material(rest,right,0,&original),SULFUR_STATUS_SUCCESS);
    assert_int_not_equal(original,UINT32_MAX);
    assert_int_equal(sulfur_scene_instance_set_material(pose,right,0,UINT32_MAX),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_material(pose,right,0,&current),SULFUR_STATUS_SUCCESS);
    assert_int_equal(current,UINT32_MAX);
    assert_int_equal(sulfur_scene_instance_get_material(rest,right,0,&current),SULFUR_STATUS_SUCCESS);
    assert_int_equal(current,original);
    const uint32_t tip = node_named(scene, "JointTip");
    const sulfur_animation_sample sample = {.clip = clip, .time = .25, .node_mapping = mapping, .mapping_count = source->node_count};
    assert_int_equal(sulfur_animation_apply(pose, &sample, NULL, 0.f), SULFUR_STATUS_SUCCESS);
    sulfur_mat4f world;
    assert_int_equal(sulfur_scene_instance_get_node(pose, tip, NULL, &world, NULL), SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[7], .325, 1e-5f);
    assert_int_equal(sulfur_animation_apply(pose,&sample,NULL,.5f),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_get_node(pose,tip,NULL,&world,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[7],.1625,1e-5f);
    assert_int_equal(sulfur_scene_instance_get_node(rest, tip, NULL, &world, NULL), SULFUR_STATUS_SUCCESS);
    assert_float_equal(world.m[7], 0, 1e-5f);
    sulfur_scene_asset incompatible = *scene;
    incompatible.unit_meters = 42.;
    sulfur_animation_binding_diagnostic details;
    assert_int_equal(sulfur_animation_bind_with_diagnostic(source,clip,&incompatible,NULL,mapping,source->node_count,&details),
        SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(details.issue,SULFUR_ANIMATION_BINDING_COORDINATES);
    sulfur_scene_instance_destroy(rest);
    sulfur_scene_instance_destroy(pose);
    sulfur_fbx_destroy(motion);
    sulfur_fbx_destroy(asset);
}

static void test_ufbx_reference(void **state)
{
    (void)state;
    sulfur_fbx *asset = load(GALLERY, NULL);
    const sulfur_scene_asset *scene = sulfur_fbx_get_scene(asset);
    const uint32_t badge = node_named(scene, "BadgeLeft");
    const sulfur_animation_clip *clip = &scene->clips[clip_named(scene, "Lift")];
    sulfur_scene_instance *pose = NULL;
    assert_int_equal(sulfur_scene_instance_create(scene, &pose), SULFUR_STATUS_SUCCESS);
    const ufbx_load_opts options = {.ignore_embedded = true, .inherit_mode_handling = UFBX_INHERIT_MODE_HANDLING_HELPER_NODES,
        .space_conversion = UFBX_SPACE_CONVERSION_MODIFY_GEOMETRY};
    ufbx_error error;
    ufbx_scene *reference = ufbx_load_file(GALLERY, &options, &error);
    assert_non_null(reference);
    const ufbx_anim *animation = NULL;
    for (size_t i = 0U; i < reference->anim_stacks.count; ++i) {
        if (strcmp(reference->anim_stacks.data[i]->name.data,"Lift") == 0) animation = reference->anim_stacks.data[i]->anim;
    }
    assert_non_null(animation);
    const double times[] = {.125,.375,.5,.75};
    for (size_t i = 0U; i < sizeof(times)/sizeof(times[0]); ++i) {
        const sulfur_animation_sample sample = {.clip = clip, .time = times[i]};
        assert_int_equal(sulfur_animation_apply(pose, &sample, NULL, 0.f), SULFUR_STATUS_SUCCESS);
        sulfur_mat4f matrix;
        assert_int_equal(sulfur_scene_instance_get_node(pose,badge,NULL,&matrix,NULL), SULFUR_STATUS_SUCCESS);
        ufbx_scene *sampled = ufbx_evaluate_scene(reference,animation,times[i],NULL,&error);
        assert_non_null(sampled);
        const ufbx_node *node = ufbx_find_node(sampled,"BadgeLeft");
        assert_non_null(node);
        const ufbx_matrix expected = node->node_to_world;
        assert_float_equal(matrix.m[0],expected.m00,.001f);
        assert_float_equal(matrix.m[1],expected.m01,.001f);
        assert_float_equal(matrix.m[3],expected.m03,.001f);
        assert_float_equal(matrix.m[4],expected.m10,.001f);
        assert_float_equal(matrix.m[5],expected.m11,.001f);
        assert_float_equal(matrix.m[7],expected.m13,.001f);
        ufbx_free_scene(sampled);
    }
    ufbx_free_scene(reference);
    sulfur_scene_instance_destroy(pose);
    sulfur_fbx_destroy(asset);
}

static void test_units_and_load_options(void **state)
{
    (void)state;
    sulfur_fbx_configuration config;
    sulfur_fbx_configuration_default(&config);
    config.target_unit_meters = .1;
    config.target_axes = (sulfur_fbx_axes){SULFUR_FBX_AXIS_POSITIVE_X, SULFUR_FBX_AXIS_POSITIVE_Y, SULFUR_FBX_AXIS_NEGATIVE_Z};
    config.load_animation = false;
    config.load_textures = false;
    config.load_materials = false;
    config.load_skeletons = false;
    config.load_morphs = false;
    sulfur_fbx *asset = load(GALLERY,&config);
    const sulfur_scene_asset *scene = sulfur_fbx_get_scene(asset);
    assert_float_equal(scene->unit_meters,.1,1e-7);
    assert_int_equal(scene->clip_count,0U);
    const uint32_t right = node_named(scene,"BadgeRight");
    const uint32_t panel = node_named(scene,"Panel");
    assert_null(scene->meshes[scene->nodes[panel].mesh].skin);
    assert_null(scene->meshes[scene->nodes[panel].mesh].morphs);
    assert_int_equal(scene->meshes[scene->nodes[panel].mesh].geometry.image_count,0U);
    sulfur_scene_instance *pose = NULL;
    assert_int_equal(sulfur_scene_instance_create(scene,&pose),SULFUR_STATUS_SUCCESS);
    sulfur_mat4f matrix;
    assert_int_equal(sulfur_scene_instance_get_node(pose,right,NULL,&matrix,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(matrix.m[3],12.5,1e-4f);
    sulfur_scene_instance_destroy(pose);
    sulfur_fbx_destroy(asset);
}

static void test_animation_runtime(void **state)
{
    (void)state;
    const sulfur_animation_key keys[] = {{.time = 0., .interpolation = SULFUR_ANIMATION_STEP}, {.time = .5, .value = {4,0,0,0}},
        {.time = 1., .value = {6,0,0,0}}};
    const sulfur_animation_track track = {.target = SULFUR_ANIMATION_SCALAR, .keys = keys, .key_count = 3};
    sulfur_vec4f value;
    assert_int_equal(sulfur_animation_track_sample(&track, .49, &value), SULFUR_STATUS_SUCCESS);
    assert_float_equal(value.x, 0, 1e-6);
    assert_int_equal(sulfur_animation_track_sample(&track, .75, &value), SULFUR_STATUS_SUCCESS);
    assert_float_equal(value.x, 5, 1e-6);
    const sulfur_animation_clip clip = {.start = 0., .end = 1.};
    sulfur_animation_playback playback = {.time = .125, .speed = -1., .loop = true};
    assert_int_equal(sulfur_animation_playback_advance(&clip, .25, &playback), SULFUR_STATUS_SUCCESS);
    assert_float_equal(playback.time, .875, 1e-6);
    playback.paused = true;
    assert_int_equal(sulfur_animation_playback_advance(&clip, 2., &playback), SULFUR_STATUS_SUCCESS);
    assert_float_equal(playback.time, .875, 1e-6);
}

static void test_limits_and_dispatch(void **state)
{
    (void)state;
    sulfur_fbx_configuration config;
    sulfur_fbx_configuration_default(&config);
    config.max_nodes = 2U;
    sulfur_fbx *asset = NULL;
    sulfur_fbx_diagnostic diagnostic;
    assert_int_equal(sulfur_fbx_load_file(GALLERY, &config, &diagnostic, &asset), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(diagnostic.kind, SULFUR_FBX_DIAGNOSTIC_LIMIT);
    assert_null(asset);
    assert_int_equal(sulfur_fbx_load_memory("Kaydara FBX Binary  \0\x1a", 23, "cut.fbx", NULL, &diagnostic, &asset),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(asset);
    sulfur_fbx_configuration_default(&config);
    config.max_parser_allocations = 1;
    assert_int_equal(sulfur_fbx_load_file(GALLERY, &config, &diagnostic, &asset), SULFUR_STATUS_INVALID_RANGE);
    assert_null(asset);
    const char obj[] = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    sulfur_model *model = NULL;
    assert_int_equal(sulfur_model_load_memory(obj, sizeof(obj)-1U, NULL, NULL, NULL, &model), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_model_get_scene(model)->meshes[0].geometry.index_count, 3);
    sulfur_scene_instance *instance;
    assert_int_equal(sulfur_scene_instance_create(sulfur_model_get_scene(model),&instance),SULFUR_STATUS_SUCCESS);
    sulfur_model_destroy(model);
    assert_int_equal(sulfur_scene_node_mesh(instance,0)->geometry.index_count,3);
    sulfur_scene_instance_destroy(instance);
    const sulfur_model_configuration model_config = {.format = SULFUR_MODEL_FBX};
    assert_int_equal(sulfur_model_load_file(GALLERY,&model_config,NULL,&model),SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_model_get_scene(model)->mesh_count > 0);
    sulfur_model_destroy(model);
    FILE *file = fopen(GALLERY,"rb");
    assert_non_null(file);
    assert_int_equal(fseek(file,0,SEEK_END),0);
    const long size = ftell(file);
    assert_true(size > 0);
    assert_int_equal(fseek(file,0,SEEK_SET),0);
    void *bytes = malloc((size_t)size);
    assert_non_null(bytes);
    assert_int_equal(fread(bytes,1,(size_t)size,file),(size_t)size);
    assert_int_equal(fclose(file),0);
    assert_int_equal(sulfur_model_load_memory(bytes,(size_t)size,NULL,NULL,NULL,&model),SULFUR_STATUS_SUCCESS);
    free(bytes);
    assert_true(sulfur_model_get_scene(model)->mesh_count > 0);
    sulfur_model_destroy(model);
}

static void test_uv_sets(void **state)
{
    (void)state;
    const char ascii[] = "; FBX 7.4.0 project file\n"
        "FBXHeaderExtension: { FBXHeaderVersion: 1003 FBXVersion: 7400 }\n"
        "Objects: {\n"
        "  Geometry: 1, \"Geometry::Triangle\", \"Mesh\" {\n"
        "    Vertices: *9 { a: 0,0,0,1,0,0,0,1,0 }\n"
        "    PolygonVertexIndex: *3 { a: 0,1,-3 }\n"
        "    LayerElementUV: 0 {\n"
        "      Version: 101 Name: \"base\" MappingInformationType: \"ByPolygonVertex\" ReferenceInformationType: \"IndexToDirect\"\n"
        "      UV: *6 { a: 0,0,1,0,0,1 } UVIndex: *3 { a: 0,1,2 }\n"
        "    }\n"
        "    LayerElementUV: 1 {\n"
        "      Version: 101 Name: \"other\" MappingInformationType: \"ByPolygonVertex\" ReferenceInformationType: \"IndexToDirect\"\n"
        "      UV: *6 { a: 2,2,3,2,2,3 } UVIndex: *3 { a: 2,1,0 }\n"
        "    }\n"
        "    Layer: 0 { Version: 100 LayerElement: { Type: \"LayerElementUV\" TypedIndex: 0 } }\n"
        "    Layer: 1 { Version: 100 LayerElement: { Type: \"LayerElementUV\" TypedIndex: 1 } }\n"
        "  }\n"
        "  Model: 2, \"Model::Triangle\", \"Mesh\" { Version: 232 }\n"
        "}\n"
        "Connections: { C: \"OO\",1,2 C: \"OO\",2,0 }\n";
    sulfur_fbx *fbx;
    assert_int_equal(sulfur_fbx_load_memory(ascii,sizeof(ascii)-1,"uv-sets.fbx",NULL,NULL,&fbx),SULFUR_STATUS_SUCCESS);
    const sulfur_scene_mesh *mesh = &sulfur_fbx_get_scene(fbx)->meshes[0];
    assert_int_equal(mesh->geometry.attribute_set_count,2);
    assert_non_null(mesh->source_mappings);
    sulfur_mesh_attribute_set uv;
    assert_int_equal(sulfur_mesh_asset_get_attribute_set(&mesh->geometry,SULFUR_MESH_TEXCOORD,2,&uv),SULFUR_STATUS_SUCCESS);
    assert_string_equal(uv.name,"other");
    assert_int_equal(uv.source_indices[mesh->geometry.indices[0]],2);
    assert_float_equal(((const sulfur_vec2f *)uv.data)[mesh->geometry.indices[0]].y,3.f,.0001f);
    sulfur_fbx_destroy(fbx);
}

int main(void)
{
    const struct CMUnitTest tests[] = {cmocka_unit_test(test_binary_scene), cmocka_unit_test(test_motion_binding),
        cmocka_unit_test(test_ufbx_reference), cmocka_unit_test(test_units_and_load_options),
        cmocka_unit_test(test_animation_runtime), cmocka_unit_test(test_limits_and_dispatch),cmocka_unit_test(test_uv_sets)};
    return cmocka_run_group_tests(tests, NULL, NULL);
}
