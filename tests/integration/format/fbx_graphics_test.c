#include <sulfur/math.h>
#include <sulfur/format/fbx.h>
#include <sulfur/graphics_scene.h>

#include <setjmp.h>
#include <stdarg.h>
#include <cmocka.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { WIDTH = 112, HEIGHT = 112, COUNT = 8 };

typedef struct fixture {
    sulfur_fbx *fbx;
    const sulfur_scene_asset *scene;
    sulfur_scene_asset test_scene;
    sulfur_scene_mesh *test_meshes;
    sulfur_scene_morph morph;
    sulfur_morph_shape shapes[2];
    sulfur_scene_skin skin;
    uint32_t offsets[COUNT + 1U];
    sulfur_vec3f base_tangents[COUNT];
    sulfur_vec3f target_tangents[COUNT];
    const sulfur_scene_mesh *panel;
    sulfur_scene_instance *pose;
    sulfur_graphics_context *graphics;
    sulfur_graphics_target *target;
    sulfur_graphics_mesh *mesh;
    sulfur_graphics_mesh_deformer *deformer;
    uint32_t node;
} fixture;

static int setup(void **state)
{
    static fixture f;
    f = (fixture){0};
    *state = &f;
    assert_int_equal(sulfur_fbx_load_file("examples/graphics/fbx_gallery.fbx", NULL, NULL, &f.fbx), SULFUR_STATUS_SUCCESS);
    f.scene = sulfur_fbx_get_scene(f.fbx);
    for (uint32_t i = 0U; i < f.scene->node_count; ++i) {
        if (strcmp(f.scene->nodes[i].name, "Panel") == 0) {
            f.node = i;
            f.panel = &f.scene->meshes[f.scene->nodes[i].mesh];
            break;
        }
    }
    assert_non_null(f.panel);
    assert_int_equal(f.panel->geometry.vertex_count, COUNT);
    assert_true(f.panel->geometry.image_count >= 1U);
    const uint32_t panel_index = f.scene->nodes[f.node].mesh;
    f.test_scene = *f.scene;
    f.test_meshes = malloc((size_t)f.scene->mesh_count * sizeof(*f.test_meshes));
    assert_non_null(f.test_meshes);
    memcpy(f.test_meshes,f.scene->meshes,(size_t)f.scene->mesh_count * sizeof(*f.test_meshes));
    f.test_scene.meshes = f.test_meshes;
    f.scene = &f.test_scene;
    sulfur_scene_mesh *panel = &f.test_meshes[panel_index];
    f.panel = panel;
    f.morph = panel->morphs[0];
    assert_int_equal(f.morph.shape_count,2U);
    memcpy(f.shapes,f.morph.shapes,sizeof(f.shapes));
    f.morph.shapes = f.shapes;
    for (unsigned i=0U;i<COUNT;++i) {
        f.base_tangents[i] = (sulfur_vec3f){1,0,0};
        f.target_tangents[i] = (sulfur_vec3f){0,.25f,0};
    }
    f.shapes[1].tangents = f.target_tangents;
    panel->tangents = f.base_tangents;
    panel->morphs = &f.morph;
    f.skin = *panel->skin;
    memcpy(f.offsets,f.skin.first_influence,sizeof(f.offsets));
    f.offsets[0] = f.offsets[1];
    f.skin.first_influence = f.offsets;
    panel->skin = &f.skin;
    assert_int_equal(sulfur_scene_instance_create(f.scene, &f.pose), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_context_create(&f.graphics), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_offscreen_target_create(f.graphics, WIDTH, HEIGHT, &f.target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_mesh_create(f.graphics, &f.panel->geometry, &f.mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_mesh_deformer_create(f.mesh, f.panel, 1U, &f.deformer), SULFUR_STATUS_SUCCESS);
    return 0;
}

static int teardown(void **state)
{
    fixture *f = *state;
    sulfur_graphics_target_destroy(f->target);
    if (f->deformer != NULL) assert_int_equal(sulfur_graphics_mesh_deformer_destroy(f->deformer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_mesh_destroy(f->mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_context_destroy(f->graphics), SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance_destroy(f->pose);
    free(f->test_meshes);
    sulfur_fbx_destroy(f->fbx);
    return 0;
}

static void capture(fixture *f, const sulfur_graphics_mesh_deformer *deformer, bool lit, uint8_t *pixels)
{
    const sulfur_graphics_light light = {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL,.enabled = true,
        .color = {.3f,.6f,.8f},.direction = {0,0,-1},.intensity = .45f};
    sulfur_graphics_mesh_draw draw = {.model = sulfur_transform_translation_f32((sulfur_vec3f){0,0,-3.f}),
        .view = sulfur_mat4f_identity(), .depth = {.test = true, .write = true}, .unlit = !lit, .deformer = deformer,
        .lights = lit ? &light : NULL, .light_count = lit ? 1U : 0U};
    assert_int_equal(sulfur_transform_orthographic_f32(-2.f,2.f,-2.f,2.f,.1f,10.f,&draw.projection), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_begin(f->target,WIDTH,HEIGHT,1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_clear(f->target,(sulfur_graphics_color){0,0,0,1}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_draw_mesh(f->target,f->mesh,&draw), SULFUR_STATUS_SUCCESS);
    if (deformer != NULL) {
        assert_int_equal(sulfur_graphics_mesh_deformer_update(f->deformer,f->pose,f->node,SULFUR_DEFORMATION_VULKAN,NULL),
            SULFUR_STATUS_RESOURCE_BUSY);
    }
    assert_int_equal(sulfur_graphics_end(f->target), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_target_read_rgba8(f->target,pixels,WIDTH*HEIGHT*4U), SULFUR_STATUS_SUCCESS);
}

static void test_deformation_render(void **state)
{
    fixture *f = *state;
    uint8_t rest[WIDTH * HEIGHT * 4U], cpu[sizeof(rest)], gpu[sizeof(rest)];
    capture(f,NULL,false,rest);
    const sulfur_animation_clip *clip = NULL;
    for (uint32_t i = 0U; i < f->scene->clip_count; ++i) {
        if (strcmp(f->scene->clips[i].name, "Lift") == 0) clip = &f->scene->clips[i];
    }
    assert_non_null(clip);
    const sulfur_animation_sample sample = {.clip = clip, .time = .5};
    assert_int_equal(sulfur_animation_apply(f->pose,&sample,NULL,0.f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_mesh_deformer_update(f->deformer,f->pose,f->node,SULFUR_DEFORMATION_CPU,NULL), SULFUR_STATUS_SUCCESS);
    capture(f,f->deformer,false,cpu);
    sulfur_compute_timing timing;
    assert_int_equal(sulfur_graphics_mesh_deformer_update(f->deformer,f->pose,f->node,SULFUR_DEFORMATION_VULKAN,&timing), SULFUR_STATUS_SUCCESS);
    assert_int_equal(timing.stage_count, 1);
    capture(f,f->deformer,false,gpu);
    sulfur_vec3f positions[COUNT], normals[COUNT], tangents[COUNT];
    assert_int_equal(sulfur_scene_deform_cpu(f->pose,f->node,positions,normals,tangents,COUNT), SULFUR_STATUS_SUCCESS);
    sulfur_buffer *vertices;
    uint32_t stride;
    assert_int_equal(sulfur_graphics_mesh_deformer_get_vertices(f->deformer,&vertices,&stride), SULFUR_STATUS_SUCCESS);
    assert_int_equal(stride, 12U*sizeof(float));
    float computed[COUNT][12];
    assert_int_equal(sulfur_buffer_read(vertices,0U,computed,sizeof(computed)), SULFUR_STATUS_SUCCESS);
    sulfur_buffer *tangent_buffer = NULL;
    assert_int_equal(sulfur_graphics_mesh_deformer_get_tangents(f->deformer,&tangent_buffer),SULFUR_STATUS_SUCCESS);
    sulfur_vec3f computed_tangents[COUNT];
    assert_int_equal(sulfur_buffer_read(tangent_buffer,0U,computed_tangents,sizeof(computed_tangents)),SULFUR_STATUS_SUCCESS);
    for (unsigned i=0U;i<COUNT;++i) {
        assert_true(sulfur_vec3f_approx_equal(computed_tangents[i],tangents[i],2e-5f,2e-5f));
        assert_float_equal(computed[i][0],positions[i].x,2e-5f);
        assert_float_equal(computed[i][1],positions[i].y,2e-5f);
        assert_float_equal(computed[i][2],positions[i].z,2e-5f);
        assert_float_equal(computed[i][9],normals[i].x,2e-5f);
        assert_float_equal(computed[i][10],normals[i].y,2e-5f);
        assert_float_equal(computed[i][11],normals[i].z,2e-5f);
    }
    size_t colored = 0U, changed = 0U;
    for (size_t i=0U;i<sizeof(rest);i+=4U) {
        colored += rest[i]!=0U || rest[i+1U]!=0U || rest[i+2U]!=0U;
        changed += memcmp(&rest[i],&gpu[i],3U)!=0;
        for (size_t c=0U;c<3U;++c) assert_true(abs((int)gpu[i+c] - cpu[i+c]) <= 2);
    }
    assert_true(colored > 500U);
    assert_true(changed > 200U);
    capture(f,f->deformer,true,cpu);
    const size_t panel_pixel = 4U * (HEIGHT / 2U * WIDTH + WIDTH / 2U);
    assert_true(cpu[panel_pixel] < gpu[panel_pixel] || cpu[panel_pixel + 1U] < gpu[panel_pixel + 1U] ||
        cpu[panel_pixel + 2U] < gpu[panel_pixel + 2U]);
    assert_int_equal(sulfur_graphics_mesh_destroy(f->mesh), SULFUR_STATUS_RESOURCE_BUSY);
}

static void test_full_math_linkage(void **state)
{
    (void)state;
    sulfur_math_context *math = NULL;
    assert_int_equal(sulfur_math_context_create(&math), SULFUR_STATUS_SUCCESS);
    const sulfur_vec3d point[] = {{1, 2, 3}};
    const sulfur_mat4d translate = sulfur_transform_translation_f64((sulfur_vec3d){4, -2, 7});
    sulfur_vec3d output[1];
    assert_int_equal(sulfur_transform_points_f64(math, translate, point, output, 1), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_vec3d_approx_equal(output[0], (sulfur_vec3d){5,0,10}, 1e-13, 1e-13));
    sulfur_math_context_destroy(math);
}

static void test_shared_scene_render(void **state)
{
    fixture *f = *state;
    const sulfur_vec3f vertices[] = {{-.5f, -.5f, 0}, {.5f, -.5f, 0}, {0, .65f, 0}};
    const uint32_t indices[] = {0, 1, 2};
    const sulfur_mesh_section section = {.index_count = 3U, .topology = SULFUR_MESH_TRIANGLES, .material = 0U};
    const sulfur_mesh_map absent = sulfur_mesh_map_default();
    const sulfur_mesh_material materials[] = {
        {.diffuse = {1, .03f, .03f}, .opacity = 1.f, .shading = SULFUR_MESH_SHADING_DIFFUSE,
            .diffuse_map = absent, .opacity_map = absent, .bump_map = absent},
        {.diffuse = {.03f, 1, .03f}, .opacity = 1.f, .shading = SULFUR_MESH_SHADING_DIFFUSE,
            .diffuse_map = absent, .opacity_map = absent, .bump_map = absent},
    };
    const sulfur_scene_mesh source = {.geometry = {.positions = vertices, .vertex_count = 3U,
        .indices = indices, .index_count = 3U, .sections = &section, .section_count = 1U,
        .materials = materials, .material_count = 2U}};
    sulfur_scene *scene = NULL;
    assert_int_equal(sulfur_scene_create(NULL, &scene), SULFUR_STATUS_SUCCESS);
    uint32_t mesh_id, definition, a, b;
    assert_int_equal(sulfur_scene_add_mesh(scene, &source, &mesh_id), SULFUR_STATUS_SUCCESS);
    sulfur_scene_node node = sulfur_scene_node_default();
    node.mesh = mesh_id;
    assert_int_equal(sulfur_scene_add_definition(scene, &node, &definition), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene, definition, UINT32_MAX, &a), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instantiate(scene, definition, UINT32_MAX, &b), SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *instance = NULL;
    assert_int_equal(sulfur_scene_instance_create(sulfur_scene_get_asset(scene), &instance), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_local(instance, a,
        sulfur_transform_translation_f32((sulfur_vec3f){-1, 0, -2})), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_local(instance, b,
        sulfur_transform_translation_f32((sulfur_vec3f){1, 0, -2})), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_material(instance, b, 0U, 1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_set_visible(instance, b, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_scene_instance_update(instance), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_mesh *mesh = NULL, *variant = NULL;
    assert_int_equal(sulfur_graphics_mesh_create(f->graphics, &source.geometry, &mesh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_mesh_create_occurrence_variant(mesh, instance, a, &variant), SULFUR_STATUS_SUCCESS);
    assert_null(variant);
    assert_int_equal(sulfur_graphics_mesh_create_occurrence_variant(mesh, instance, b, &variant), SULFUR_STATUS_SUCCESS);
    assert_non_null(variant);
    uint64_t mesh_bytes, variant_bytes;
    assert_int_equal(sulfur_graphics_mesh_get_allocation(mesh, &mesh_bytes), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_mesh_get_allocation(variant, &variant_bytes), SULFUR_STATUS_SUCCESS);
    assert_true(mesh_bytes > 0U);
    assert_int_equal(variant_bytes, 0U);
    sulfur_graphics_mesh_draw draw = {.view = sulfur_mat4f_identity(), .unlit = true};
    assert_int_equal(sulfur_transform_orthographic_f32(-2.f,2.f,-2.f,2.f,.1f,10.f,&draw.projection), SULFUR_STATUS_SUCCESS);
    const size_t left = 4U * (HEIGHT / 2U * WIDTH + WIDTH / 4U);
    const size_t right = 4U * (HEIGHT / 2U * WIDTH + 3U * WIDTH / 4U);
    uint8_t pixels[WIDTH * HEIGHT * 4U];
    for (unsigned frame = 0U; frame < 2U; ++frame) {
        assert_int_equal(sulfur_graphics_begin(f->target, WIDTH, HEIGHT, 1U), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_clear(f->target, (sulfur_graphics_color){0,0,0,1}), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_draw_scene_mesh(f->target, mesh, instance, a, (sulfur_vec3d){0}, &draw),
            SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_draw_scene_mesh(f->target, variant, instance, b, (sulfur_vec3d){0}, &draw),
            SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_end(f->target), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_target_read_rgba8(f->target, pixels, sizeof(pixels)), SULFUR_STATUS_SUCCESS);
        assert_true(pixels[right + 1U] > pixels[right] + 40);
        if (frame == 0U) {
            assert_true(pixels[left] > pixels[left + 1U] + 40);
            assert_int_equal(sulfur_scene_instance_set_definition_visible(instance, definition, false), SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_scene_instance_update(instance), SULFUR_STATUS_SUCCESS);
        } else {
            assert_int_equal(pixels[left], 0U);
        }
    }
    assert_int_equal(sulfur_graphics_mesh_destroy(mesh), SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(sulfur_graphics_mesh_destroy(variant), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_mesh_destroy(mesh), SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance_destroy(instance);
    sulfur_scene_destroy(scene);
}

static void test_imported_appearance(void **state)
{
    fixture *f = *state;
    static const char ascii[] =
        "; FBX 7.4.0 project file\n"
        "FBXHeaderExtension: {\n FBXHeaderVersion: 1003\n FBXVersion: 7400\n}\n"
        "GlobalSettings: {\n Version: 1000\n Properties70: {\n"
        " P: \"UnitScaleFactor\", \"double\", \"Number\", \"\", 100\n }\n}\n"
        "Objects: {\n"
        " Model: 1, \"Model::Surface\", \"Mesh\" {\n Version: 232\n }\n"
        " Geometry: 2, \"Geometry::Surface\", \"Mesh\" {\n GeometryVersion: 124\n"
        " Vertices: *9 {\n a: -1,-1,0,1,-1,0,0,1,0\n }\n"
        " PolygonVertexIndex: *3 {\n a: 0,1,-3\n }\n"
        " LayerElementMaterial: 0 {\n Version: 101\n Name: \"\"\n"
        " MappingInformationType: \"AllSame\"\n ReferenceInformationType: \"IndexToDirect\"\n"
        " Materials: *1 {\n a: 0\n }\n }\n"
        " Layer: 0 {\n Version: 100\n LayerElement: {\n Type: \"LayerElementMaterial\"\n TypedIndex: 0\n }\n }\n }\n"
        " Material: 3, \"Material::Physical\", \"\" {\n Version: 102\n ShadingModel: \"unknown\"\n Properties70: {\n"
        " P: \"3dsMax|ClassIDa\", \"int\", \"Integer\", \"\", 1030429932\n"
        " P: \"3dsMax|ClassIDb\", \"int\", \"Integer\", \"\", -559038463\n"
        " P: \"3dsMax|Parameters|base_color\", \"Color\", \"\", \"A\", .72,.42,.2\n"
        " P: \"3dsMax|Parameters|base_weight\", \"double\", \"Number\", \"\", 1\n"
        " P: \"3dsMax|Parameters|roughness\", \"double\", \"Number\", \"\", .42\n"
        " P: \"3dsMax|Parameters|metalness\", \"double\", \"Number\", \"\", .6\n"
        " P: \"3dsMax|Parameters|reflectivity\", \"double\", \"Number\", \"\", .2\n }\n }\n"
        " Model: 4, \"Model::Light\", \"Light\" {\n Version: 232\n Properties70: {\n"
        " P: \"Lcl Translation\", \"Lcl Translation\", \"\", \"A\", 0,0,2\n }\n }\n"
        " NodeAttribute: 5, \"NodeAttribute::Light\", \"Light\" {\n Properties70: {\n"
        " P: \"LightType\", \"enum\", \"\", \"\", 0\n"
        " P: \"InnerAngle\", \"double\", \"Number\", \"\", 30\n"
        " P: \"OuterAngle\", \"double\", \"Number\", \"\", 60\n"
        " P: \"EnableFarAttenuation\", \"bool\", \"\", \"\", 0\n"
        " P: \"FarAttenuationEnd\", \"double\", \"Number\", \"\", 7\n"
        " P: \"AreaLightShape\", \"enum\", \"\", \"\", 1\n"
        " P: \"DecayType\", \"enum\", \"\", \"\", 1\n"
        " P: \"Intensity\", \"double\", \"Number\", \"\", 75\n"
        " P: \"Color\", \"Color\", \"\", \"A\", 1,.85,.6\n }\n }\n }\n"
        "Connections: {\n C: \"OO\",1,0\n C: \"OO\",2,1\n C: \"OO\",3,1\n C: \"OO\",4,0\n C: \"OO\",5,4\n }\n";
    sulfur_fbx *fbx;
    assert_int_equal(sulfur_fbx_load_memory(ascii,sizeof(ascii)-1U,"appearance.fbx",NULL,NULL,&fbx), SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_fbx_get_scene(fbx);
    assert_int_equal(asset->mesh_count,1U);
    assert_int_equal(asset->light_count,1U);
    uint32_t light_node = UINT32_MAX;
    for (uint32_t i = 0U; i < asset->node_count; ++i) {
        if (asset->nodes[i].light == 0U) light_node = i;
    }
    assert_int_not_equal(light_node, UINT32_MAX);
    sulfur_scene_instance *imported;
    assert_int_equal(sulfur_scene_instance_create(asset,&imported), SULFUR_STATUS_SUCCESS);
    sulfur_graphics_light imported_light;
    assert_int_equal(sulfur_graphics_scene_light_prepare(imported,light_node,UINT32_MAX,(sulfur_vec3d){0},&imported_light),
        SULFUR_STATUS_SUCCESS);
    assert_true(imported_light.enabled);
    assert_int_equal(imported_light.profile.attenuation,SULFUR_LIGHT_INVERSE_LINEAR);
    assert_float_equal(imported_light.intensity,.75f,1e-7f);
    assert_float_equal(imported_light.position.z,2.f,1e-7f);
    assert_float_equal(imported_light.color.y,.85f,1e-7f);

    sulfur_scene_light authored = sulfur_scene_light_default(SULFUR_LIGHT_POINT);
    authored.intensity = .75f;
    authored.color = (sulfur_vec3f){1,.85f,.6f};
    authored.position.z = 2.;
    authored.profile.attenuation = SULFUR_LIGHT_INVERSE_LINEAR;
    sulfur_scene_node node = sulfur_scene_node_default();
    node.light = 0U;
    const sulfur_scene_asset native = {.nodes=&node,.node_count=1U,.lights=&authored,.light_count=1U,.unit_meters=1.};
    sulfur_scene_instance *authored_scene;
    assert_int_equal(sulfur_scene_instance_create(&native,&authored_scene),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_light authored_light;
    assert_int_equal(sulfur_graphics_scene_light_prepare(authored_scene,0U,UINT32_MAX,(sulfur_vec3d){0},&authored_light),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(imported_light.type,authored_light.type);
    assert_float_equal(imported_light.profile.distance_scale,authored_light.profile.distance_scale,1e-7f);

    const sulfur_mesh_asset *geometry = &asset->meshes[0].geometry;
    assert_int_equal(geometry->section_count,1U);
    sulfur_mesh_material material = sulfur_mesh_material_default(SULFUR_SHADING_PBR);
    material.diffuse = (sulfur_vec3f){.72f,.42f,.2f};
    material.pbr.roughness = .42f;
    material.pbr.metallic = .6f;
    material.pbr.specular_reflectance = .2f;
    sulfur_mesh_section section = geometry->sections[0];
    section.material = 0U;
    sulfur_mesh_asset mesh = *geometry;
    mesh.sections = &section;
    mesh.materials = &material;
    mesh.material_count = 1U;
    sulfur_graphics_mesh *prepared[2];
    assert_int_equal(sulfur_graphics_mesh_create(f->graphics,geometry,&prepared[0]),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_graphics_mesh_create(f->graphics,&mesh,&prepared[1]),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_lit_material imported_material;
    assert_int_equal(sulfur_graphics_mesh_get_material(prepared[0],0U,&imported_material),SULFUR_STATUS_SUCCESS);
    assert_int_equal(imported_material.surface.shading,SULFUR_SHADING_PBR);
    assert_float_equal(imported_material.metallic,material.pbr.metallic,1e-7f);
    assert_float_equal(imported_material.roughness,material.pbr.roughness,1e-7f);
    assert_float_equal(imported_material.surface.diffuse.y,material.diffuse.y,1e-7f);

    uint8_t pixels[2][WIDTH*HEIGHT*4U];
    const sulfur_mat4f identity = sulfur_mat4f_identity();
    const sulfur_graphics_light lamps[] = {imported_light,authored_light};
    for (unsigned i = 0U; i < 2U; ++i) {
        const sulfur_graphics_mesh_draw draw = {.model=identity,.view=identity,.projection=identity,
            .lights=&lamps[i],.light_count=1U};
        assert_int_equal(sulfur_graphics_begin(f->target,WIDTH,HEIGHT,1U),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_clear(f->target,(sulfur_graphics_color){0,0,0,1}),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_draw_mesh(f->target,prepared[i],&draw),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_end(f->target),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_target_read_rgba8(f->target,pixels[i],sizeof(pixels[i])),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_mesh_destroy(prepared[i]),SULFUR_STATUS_SUCCESS);
    }
    const size_t center = 4U * ((HEIGHT/2U)*WIDTH+WIDTH/2U);
    assert_true(pixels[0][center] > 2U);
    assert_memory_equal(pixels[0],pixels[1],sizeof(pixels[0]));
    const sulfur_light_attenuation decays[] = {SULFUR_LIGHT_CONSTANT,SULFUR_LIGHT_INVERSE_LINEAR,
        SULFUR_LIGHT_INVERSE_SQUARE,SULFUR_LIGHT_INVERSE_CUBIC};
    for (unsigned i = 0U; i < 4U; ++i) {
        char variant[sizeof(ascii)];
        memcpy(variant,ascii,sizeof(ascii));
        char *value = strstr(variant,"DecayType");
        assert_non_null(value);
        value = strchr(value,'\n') - 1;
        assert_int_equal(*value,'1');
        *value = (char)('0'+i);
        sulfur_fbx *decay;
        assert_int_equal(sulfur_fbx_load_memory(variant,sizeof(variant)-1U,"decay.fbx",NULL,NULL,&decay),SULFUR_STATUS_SUCCESS);
        const sulfur_scene_asset *scene = sulfur_fbx_get_scene(decay);
        assert_int_equal(scene->light_count,1U);
        assert_int_equal(scene->lights[0].profile.attenuation,decays[i]);
        sulfur_fbx_destroy(decay);
    }
    char properties[sizeof(ascii)];
    memcpy(properties,ascii,sizeof(ascii));
    char *type = strstr(properties,"LightType"), *range = strstr(properties,"EnableFarAttenuation");
    assert_non_null(type);
    assert_non_null(range);
    type = strchr(type,'\n')-1;
    range = strchr(range,'\n')-1;
    *type = '2';
    *range = '1';
    sulfur_fbx *spot;
    assert_int_equal(sulfur_fbx_load_memory(properties,sizeof(ascii)-1U,"spot.fbx",NULL,NULL,&spot),SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *spot_instance;
    assert_int_equal(sulfur_scene_instance_create(sulfur_fbx_get_scene(spot),&spot_instance),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_light resolved;
    assert_int_equal(sulfur_graphics_scene_light_prepare(spot_instance,light_node,UINT32_MAX,(sulfur_vec3d){0},&resolved),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(resolved.type,SULFUR_LIGHT_SPOT);
    assert_float_equal(resolved.inner_cone,.2617994f,1e-7f);
    assert_float_equal(resolved.outer_cone,.5235988f,1e-7f);
    assert_float_equal(resolved.range,7.f,1e-7f);
    assert_float_equal(resolved.direction.y,-1.f,1e-7f);
    assert_float_equal(resolved.position.z,2.f,1e-7f);
    sulfur_scene_instance_destroy(spot_instance);
    sulfur_fbx_destroy(spot);
    *type = '3';
    sulfur_fbx *area;
    sulfur_fbx_diagnostic diagnostic;
    assert_int_equal(sulfur_fbx_load_memory(properties,sizeof(ascii)-1U,"area.fbx",NULL,&diagnostic,&area),SULFUR_STATUS_SUCCESS);
    assert_true(diagnostic.warning_count > 0U);
    assert_int_equal(sulfur_fbx_get_scene(area)->lights[0].type,SULFUR_LIGHT_UNSUPPORTED);
    assert_int_equal(sulfur_fbx_get_scene(area)->lights[0].area_shape,SULFUR_LIGHT_AREA_SPHERE);
    sulfur_scene_instance *area_instance;
    assert_int_equal(sulfur_scene_instance_create(sulfur_fbx_get_scene(area),&area_instance),SULFUR_STATUS_SUCCESS);
    size_t count, unsupported;
    assert_int_equal(sulfur_graphics_scene_lights(area_instance,UINT32_MAX,(sulfur_vec3d){0},&resolved,1U,&count,&unsupported),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(count,0U);
    assert_int_equal(unsupported,1U);
    sulfur_scene_instance_destroy(area_instance);
    sulfur_fbx_destroy(area);
    sulfur_scene_instance_destroy(authored_scene);
    sulfur_scene_instance_destroy(imported);
    sulfur_fbx_destroy(fbx);
}

static void test_fbx_scene_renderer(void **state)
{
    fixture *f = *state;
    sulfur_graphics_scene_renderer *renderer;
    assert_int_equal(sulfur_graphics_scene_renderer_create(f->graphics,f->pose,&renderer),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_draw draw = {.depth={.test=true,.write=true}};
    draw.camera.view = sulfur_transform_translation_f32((sulfur_vec3f){0,0,-5});
    assert_int_equal(sulfur_transform_perspective_f32(.72f,1.f,.1f,10.f,&draw.camera.projection),SULFUR_STATUS_SUCCESS);
    const sulfur_graphics_light fill = {.type=SULFUR_LIGHT_AMBIENT,.enabled=true,.intensity=.4f,.color={1,1,1}};
    draw.additional_lights = &fill;
    draw.additional_light_count = 1U;
    uint8_t pixels[2][WIDTH*HEIGHT*4U];
    for (unsigned i = 0U; i < 2U; ++i) {
        const sulfur_animation_sample sample = {.clip=&f->scene->clips[0],.time=i*.5};
        assert_int_equal(sulfur_animation_apply(f->pose,&sample,NULL,0.f),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer,i == 0U ? SULFUR_DEFORMATION_CPU : SULFUR_DEFORMATION_VULKAN),
            SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_begin(f->target,WIDTH,HEIGHT,1U),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_clear(f->target,(sulfur_graphics_color){0,0,0,1}),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_scene_renderer_draw(renderer,f->target,&draw),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_end(f->target),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_graphics_target_read_rgba8(f->target,pixels[i],sizeof(pixels[i])),SULFUR_STATUS_SUCCESS);
    }
    unsigned changed = 0U;
    for (size_t i = 0U; i < sizeof(pixels[0]); i += 4U) changed += memcmp(pixels[0]+i,pixels[1]+i,3U) != 0;
    assert_true(changed > 100U);
    sulfur_graphics_scene_stats stats;
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(renderer,&stats),SULFUR_STATUS_SUCCESS);
    assert_int_equal(stats.mesh_uploads,2U);
    assert_int_equal(stats.deformers,1U);
    assert_int_equal(stats.deformation_updates,2U);
    assert_true(stats.material_variants >= 1U);
    assert_int_equal(sulfur_graphics_scene_renderer_prepare(renderer,SULFUR_DEFORMATION_VULKAN),SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_stats unedited;
    assert_int_equal(sulfur_graphics_scene_renderer_get_stats(renderer,&unedited),SULFUR_STATUS_SUCCESS);
    assert_int_equal(unedited.deformation_updates,stats.deformation_updates);
    assert_int_equal(sulfur_graphics_scene_renderer_destroy(renderer),SULFUR_STATUS_SUCCESS);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_full_math_linkage), cmocka_unit_test_setup_teardown(test_deformation_render, setup, teardown),
        cmocka_unit_test_setup_teardown(test_shared_scene_render, setup, teardown),
        cmocka_unit_test_setup_teardown(test_imported_appearance, setup, teardown),
        cmocka_unit_test_setup_teardown(test_fbx_scene_renderer, setup, teardown)};
    return cmocka_run_group_tests(tests,NULL,NULL);
}
