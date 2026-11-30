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

static sulfur_fbx *load(const char *file, const sulfur_fbx_config *config)
{
    sulfur_fbx *asset = NULL;
    sulfur_fbx_diagnostic diagnostic;
    sulfur_fbx_config options;
    if (config == NULL) sulfur_fbx_config_default(&options);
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
    const sulfur_animation_sample lift = {&scene->clips[clip_named(scene, "Lift")], .5, NULL, 0};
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
    sulfur_fbx_config config;
    sulfur_fbx_config_default(&config);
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
    const sulfur_animation_sample sample = {clip, .25, mapping, source->node_count};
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
        const sulfur_animation_sample sample = {clip,times[i],NULL,0U};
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
    sulfur_fbx_config config;
    sulfur_fbx_config_default(&config);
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
    sulfur_fbx_config config;
    sulfur_fbx_config_default(&config);
    config.max_nodes = 2U;
    sulfur_fbx *asset = NULL;
    sulfur_fbx_diagnostic diagnostic;
    assert_int_equal(sulfur_fbx_load_file(GALLERY, &config, &diagnostic, &asset), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(diagnostic.kind, SULFUR_FBX_DIAGNOSTIC_LIMIT);
    assert_null(asset);
    assert_int_equal(sulfur_fbx_load_memory("Kaydara FBX Binary  \0\x1a", 23, "cut.fbx", NULL, &diagnostic, &asset),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(asset);
    sulfur_fbx_config_default(&config);
    config.max_parser_allocations = 1;
    assert_int_equal(sulfur_fbx_load_file(GALLERY, &config, &diagnostic, &asset), SULFUR_STATUS_INVALID_RANGE);
    assert_null(asset);
    const char obj[] = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    sulfur_model *model = NULL;
    assert_int_equal(sulfur_model_load_memory(obj, sizeof(obj)-1U, NULL, NULL, NULL, &model), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_model_get_scene(model)->meshes[0].geometry.index_count, 3);
    sulfur_model_destroy(model);
}

static void check_primitive(const sulfur_primitive_mesh *mesh, unsigned sections)
{
    assert_non_null(mesh);
    assert_ptr_equal(mesh->asset.positions, mesh->positions);
    assert_ptr_equal(mesh->asset.normals, mesh->normals);
    assert_ptr_equal(mesh->asset.texcoords, mesh->texcoords);
    assert_int_equal(mesh->asset.section_count, sections);
    uint32_t first = 0U;
    for (uint32_t i = 0U; i < mesh->asset.section_count; ++i) {
        assert_int_equal(mesh->sections[i].first_index, first);
        assert_int_equal(mesh->sections[i].material, UINT32_MAX);
        first += mesh->sections[i].index_count;
    }
    assert_int_equal(first, mesh->asset.index_count);
    for (uint32_t i = 0U; i < mesh->asset.vertex_count; ++i) {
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
    for (uint32_t i = 0U; i < mesh->asset.index_count; i += 3U) {
        const uint32_t a = mesh->indices[i], b = mesh->indices[i+1U], c = mesh->indices[i+2U];
        assert_true(a < mesh->asset.vertex_count && b < mesh->asset.vertex_count && c < mesh->asset.vertex_count);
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
    assert_int_equal(mesh->asset.index_count, 312U);
    assert_float_equal(mesh->asset.bounds.box.min.z,-3.f,.00001f);
    assert_float_equal(mesh->colors[0].y,.7f,.00001f);
    mesh->positions[0].x = 4.f;
    assert_int_equal(sulfur_primitive_mesh_update_bounds(mesh), SULFUR_STATUS_SUCCESS);
    assert_float_equal(mesh->asset.bounds.box.max.x,4.f,.00001f);
    sulfur_primitive_mesh_destroy(mesh);
    box.faces = SULFUR_BOX_POSITIVE_X;
    assert_int_equal(sulfur_primitive_box(&box,NULL,&mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 1U);
    assert_float_equal(mesh->asset.bounds.box.min.x,1.f,.00001f);
    sulfur_primitive_mesh_destroy(mesh);

    assert_int_equal(sulfur_primitive_sphere(2.f,16,8,&options,&mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 1U);
    assert_int_equal(mesh->asset.index_count,16U*7U*6U);
    assert_memory_equal(&mesh->positions[17],&mesh->positions[33],sizeof(sulfur_vec3f));
    assert_float_equal(mesh->texcoords[17].x,0.f,.00001f);
    assert_float_equal(mesh->texcoords[33].x,1.f,.00001f);
    assert_float_equal((float)mesh->asset.bounds.radius,2.f,.00001f);
    sulfur_primitive_mesh_destroy(mesh);

    assert_int_equal(sulfur_primitive_cylinder(1.f,3.f,16,3,SULFUR_REVOLVED_ALL_SURFACES,&options,&mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 3U);
    assert_float_equal(mesh->normals[0].y,0.f,.00001f);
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
    assert_float_equal(mesh->asset.bounds.box.min.z,-2.f,.00001f);
    assert_float_equal(mesh->asset.bounds.box.max.x,2.f,.00001f);
    sulfur_primitive_mesh_destroy(mesh);
    disk.inner_radius = 0;
    assert_int_equal(sulfur_primitive_disk(&disk,NULL,&mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 1U);
    assert_int_equal(mesh->asset.index_count,144U);
    sulfur_primitive_mesh_destroy(mesh);

    assert_int_equal(sulfur_primitive_torus(2,1,16,8,NULL,&mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 1U);
    assert_memory_equal(mesh->positions,mesh->positions+8U*17U,17U*sizeof(sulfur_vec3f));
    assert_float_equal(mesh->asset.bounds.box.max.x,3.f,.00001f);
    sulfur_primitive_mesh_destroy(mesh);
    assert_int_equal(sulfur_primitive_capsule(1,2,16,4,NULL,&mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 1U);
    assert_float_equal(mesh->asset.bounds.box.max.y,2.f,.00001f);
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
    assert_int_equal(mesh->asset.index_count,12U);
    assert_int_equal(mesh->asset.vertex_count,6U);
    assert_float_equal(mesh->asset.bounds.box.max.y,2.f,.00001f);
    float forward_y = 0.f;
    for (uint32_t i = 0U; i < mesh->asset.vertex_count; ++i) {
        if (mesh->positions[i].x == -2.f && mesh->positions[i].z == .5f) {
            forward_y = mesh->normals[i].y;
            assert_float_equal(mesh->colors[i].x, 1.f, .00001f);
        }
    }
    sulfur_primitive_mesh_destroy(mesh);
    desc.diagonal = SULFUR_ELEVATION_DIAGONAL_BACKWARD;
    assert_int_equal(sulfur_primitive_elevation_grid(&desc,NULL,&mesh), SULFUR_STATUS_SUCCESS);
    for (uint32_t i = 0U; i < mesh->asset.vertex_count; ++i) {
        if (mesh->positions[i].x == -2.f && mesh->positions[i].z == .5f) {
            assert_true(forward_y > mesh->normals[i].y);
        }
    }
    sulfur_primitive_mesh_destroy(mesh);
    desc.diagonal = SULFUR_ELEVATION_DIAGONAL_ALTERNATING;
    desc.flat_normals = true;
    assert_int_equal(sulfur_primitive_elevation_grid(&desc,NULL,&mesh), SULFUR_STATUS_SUCCESS);
    check_primitive(mesh, 1U);
    assert_int_equal(mesh->asset.vertex_count,12U);
    sulfur_primitive_mesh_destroy(mesh);
    desc.color_count = 5U;
    assert_int_equal(sulfur_primitive_elevation_grid(&desc,NULL,&mesh), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(mesh);
}

int main(void)
{
    const struct CMUnitTest tests[] = {cmocka_unit_test(test_binary_scene), cmocka_unit_test(test_motion_binding),
        cmocka_unit_test(test_ufbx_reference), cmocka_unit_test(test_units_and_load_options),
        cmocka_unit_test(test_animation_runtime), cmocka_unit_test(test_limits_and_dispatch),
        cmocka_unit_test(test_basic_primitives), cmocka_unit_test(test_other_primitives),
        cmocka_unit_test(test_elevation_primitive)};
    return cmocka_run_group_tests(tests, NULL, NULL);
}
