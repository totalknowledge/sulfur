#define _POSIX_C_SOURCE 200809L
#include <sulfur/format/obj.h>

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char triangle[] = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
static const uint8_t pixel_bmp[] = {
    'B','M', 58,0,0,0, 0,0,0,0, 54,0,0,0, 40,0,0,0,
    1,0,0,0, 1,0,0,0, 1,0,24,0, 0,0,0,0, 4,0,0,0,
    0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 12,40,220,0,
};

static void test_geometry(void **state)
{
    (void)state;
    const char data[] =
        "# geometry\r\no letter\r\ng front primary\r\n\tv +0e0 0 0 1 0 0\r\n"
        "v 2 0 0 2\nv 2 2 0\nv 1 1 0\nv 0 2 0\n"
        "vt .25\nvt .75 .25 2\nvt .5 1\nvn 0 0 +2.0\n"
        "s 3\nf -5/1/1 2/2/1 3//1 \\\r\n 4 5/3 # concave\n"
        "g edge\nl 1/1 -4/-2 3\no dot\ng\np +5";
    sulfur_obj *obj = NULL;
    sulfur_obj_diagnostic diagnostic;
    assert_int_equal(sulfur_obj_load_memory(data, sizeof(data) - 1, "geometry.obj", NULL, &diagnostic, &obj),
        SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_asset *mesh = sulfur_obj_get_mesh(obj);
    assert_int_equal(mesh->index_count, 14);
    assert_int_equal(mesh->section_count, 3);
    assert_int_equal(mesh->sections[0].index_count, 9);
    assert_string_equal(mesh->sections[0].object, "letter");
    assert_string_equal(mesh->sections[0].group, "front primary");
    assert_int_equal(mesh->sections[1].topology, SULFUR_MESH_LINES);
    assert_int_equal(mesh->sections[1].index_count, 4);
    assert_int_equal(mesh->sections[2].topology, SULFUR_MESH_POINTS);
    assert_string_equal(mesh->sections[2].object, "dot");
    assert_null(mesh->sections[2].group);
    assert_float_equal(mesh->positions[1].x, 2.f, 1e-6);
    assert_float_equal(mesh->texcoords[0].y, 0.f, 1e-6);
    assert_float_equal(mesh->colors[0].y, 0.f, 1e-6);
    assert_float_equal(mesh->normals[0].z, 2.f, 1e-6);
    assert_float_equal(mesh->normals[3].z, 1.f, 1e-6);
    assert_float_equal(mesh->bounds.dimensions.x, 2.0, 1e-6);
    assert_float_equal(mesh->bounds.center.y, 1.0, 1e-6);
    assert_float_equal(mesh->bounds.radius, sqrt(2.0), 1e-6);
    float area = 0.f;
    for (uint32_t i = 0; i < 9; i += 3) {
        sulfur_vec3f a = mesh->positions[mesh->indices[i]];
        sulfur_vec3f b = mesh->positions[mesh->indices[i + 1]];
        sulfur_vec3f c = mesh->positions[mesh->indices[i + 2]];
        sulfur_vec3f normal = sulfur_vec3f_cross(sulfur_vec3f_sub(b, a), sulfur_vec3f_sub(c, a));
        assert_true(normal.z > 0.f);
        area += normal.z * .5f;
    }
    assert_float_equal(area, 3.f, 1e-6);
    sulfur_obj_destroy(obj);
}

static void test_smoothing_and_deduplication(void **state)
{
    (void)state;
    const char data[] = "v 0 0 0\nv 1 0 0\nv 0 1 0\nv 0 0 1\n"
        "vt 0 0\nvt 1 1\nvn 1 0 0\ns on\nf 1/1 2 3\nf 1/2 4 2\n"
        "s 5\nf 1//1 2 3\ns off\nf 1 2 3\nf 1 4 2\n";
    sulfur_obj *obj = NULL;
    assert_int_equal(sulfur_obj_load_string(data, NULL, NULL, NULL, &obj), SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_asset *mesh = sulfur_obj_get_mesh(obj);
    uint32_t a = mesh->indices[0], b = mesh->indices[3];
    assert_int_not_equal(a, b);
    assert_int_equal(mesh->indices[1], mesh->indices[5]);
    assert_float_equal(mesh->normals[a].y, .7071068f, 1e-6);
    assert_float_equal(mesh->normals[b].z, .7071068f, 1e-6);
    assert_int_not_equal(mesh->indices[1], mesh->indices[7]);
    assert_float_equal(mesh->normals[mesh->indices[6]].x, 1.f, 1e-6);
    assert_float_equal(mesh->normals[mesh->indices[9]].z, 1.f, 1e-6);
    assert_float_equal(mesh->normals[mesh->indices[12]].y, 1.f, 1e-6);
    sulfur_obj_destroy(obj);
    const char duplicate[] = "v 0 0 0\nv -0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nvt 0 -0\n"
        "vn 0 0 1\nvn 0 0 1\nf 1/1/1 3/1/1 4/1/1\nf 2/2/2 3/2/2 4/2/2\n";
    assert_int_equal(sulfur_obj_load_string(duplicate, NULL, NULL, NULL, &obj), SULFUR_STATUS_SUCCESS);
    mesh = sulfur_obj_get_mesh(obj);
    assert_int_equal(mesh->vertex_count, 3);
    assert_memory_equal(mesh->indices, mesh->indices + 3, 3 * sizeof(uint32_t));
    sulfur_obj_destroy(obj);
}

typedef struct resolver_state {
    unsigned opened;
    unsigned released;
    bool missing;
} resolver_state;

static void resolver_release(const void *data, void *user)
{
    assert_non_null(data);
    ++((resolver_state *)user)->released;
}

static sulfur_status resolve_sample(const char *path, size_t max_bytes, void *user,
    sulfur_obj_resource *resource)
{
    resolver_state *state = user;
    const char first[] = "assets/materials/base #1.mtl";
    static const char base[] = "newmtl Red Brick\nKa .1 .2 .3\nKd .8 .3 .1\nKs .7 .6 .5\n"
        "Ke .2 .1 0\nillum 2\nNs 240\nd .8\n"
        "map_Kd -o -.1 .2 -s 3 4 -clamp on ../tex.bmp\n"
        "map_d -imfchan r ../tex.bmp\nbump -bm .5 ../rough.bmp\n";
    static const char extra[] = "newmtl Glass\nTr 0.75\nmap_Kd tex.bmp\n";
    const void *data = NULL;
    size_t size = 0;
    if (strcmp(path, first) == 0) {
        data = base;
        size = sizeof(base) - 1;
    } else if (strcmp(path, "assets/extra.mtl") == 0) {
        data = extra;
        size = sizeof(extra) - 1;
    } else if (!state->missing && (strcmp(path, "assets/tex.bmp") == 0 || strcmp(path,"assets/rough.bmp") == 0)) {
        data = pixel_bmp;
        size = sizeof(pixel_bmp);
    } else {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    assert_true(max_bytes >= size);
    *resource = (sulfur_obj_resource){data, size, resolver_release, user};
    ++state->opened;
    return SULFUR_STATUS_SUCCESS;
}

static void test_materials_and_resolver(void **state)
{
    (void)state;
    const char model[] = "mtllib \"materials/base #1.mtl\" extra.mtl\n"
        "v 0 0 0\nv 1 0 0\nv 0 1 0\ns 1\n"
        "usemtl Red Brick\nf 1 2 3\nusemtl Glass\nf 1 2 3\n";
    sulfur_obj_configuration config;
    sulfur_obj_configuration_default(&config);
    resolver_state resources = {0};
    config.resolve = resolve_sample;
    config.resolve_user = &resources;
    sulfur_obj *obj = NULL;
    sulfur_obj_diagnostic diagnostic;
    assert_int_equal(sulfur_obj_load_string(model, "assets/model.obj", &config, &diagnostic, &obj),
        SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_asset *mesh = sulfur_obj_get_mesh(obj);
    assert_int_equal(mesh->material_count, 2);
    uint32_t library_count;
    const char *const *libraries = sulfur_obj_get_material_libraries(obj, &library_count);
    assert_int_equal(library_count, 2);
    assert_string_equal(libraries[0], "assets/materials/base #1.mtl");
    assert_string_equal(libraries[1], "assets/extra.mtl");
    assert_int_equal(mesh->image_count, 2);
    assert_int_equal(mesh->vertex_count, 3);
    assert_int_equal(resources.opened, 4);
    assert_int_equal(resources.released, 4);
    const sulfur_mesh_material *red = &mesh->materials[mesh->sections[0].material];
    const sulfur_mesh_material *glass = &mesh->materials[mesh->sections[1].material];
    assert_string_equal(red->name, "Red Brick");
    assert_float_equal(red->opacity, .8f, 1e-6);
    assert_float_equal(glass->opacity, .25f, 1e-6);
    assert_float_equal(red->ambient.z, .3f, 1e-6);
    assert_float_equal(red->emissive.x, .2f, 1e-6);
    assert_int_equal(red->illumination, 2);
    assert_int_equal(red->shading, SULFUR_MESH_SHADING_SPECULAR);
    assert_float_equal(red->shininess, 240.f, 1e-6);
    assert_float_equal(red->diffuse_map.scale.y, 4.f, 1e-6);
    assert_float_equal(red->diffuse_map.offset.x, -.1f, 1e-6);
    assert_true(red->diffuse_map.clamp);
    assert_true(red->diffuse_map.flip_v);
    assert_int_equal(red->opacity_map.channel, SULFUR_MESH_MAP_RED);
    assert_int_equal(red->opacity_map.image, glass->diffuse_map.image);
    assert_string_equal(red->bump_map.path, "assets/rough.bmp");
    assert_int_not_equal(red->bump_map.image, UINT32_MAX);
    assert_float_equal(red->bump_map.strength,.5f,1e-6);
    sulfur_obj_destroy(obj);

    config.max_references = 2;
    resources = (resolver_state){0};
    assert_int_equal(sulfur_obj_load_string(model, "assets/model.obj", &config, &diagnostic, &obj),
        SULFUR_STATUS_INVALID_RANGE);
    assert_null(obj);
    assert_int_equal(resources.released, 2);
    assert_string_equal(diagnostic.file, "assets/materials/base #1.mtl");
    assert_int_equal(diagnostic.line, 9);

    config.max_references = 3;
    config.max_decoded_bytes = 3;
    resources = (resolver_state){0};
    assert_int_equal(sulfur_obj_load_string(model, "assets/model.obj", &config, &diagnostic, &obj),
        SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(resources.released, 3);
    assert_null(obj);

    resources = (resolver_state){.missing = true};
    assert_int_equal(sulfur_obj_load_string(model, "assets/model.obj", &config, &diagnostic, &obj),
        SULFUR_STATUS_TRANSFER_FAILED);
    assert_int_equal(resources.released, 2);
    assert_null(obj);

    config.load_materials = false;
    assert_int_equal(sulfur_obj_load_string(model, "assets/model.obj", &config, &diagnostic, &obj),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_obj_get_mesh(obj)->image_count, 0);
    libraries = sulfur_obj_get_material_libraries(obj, &library_count);
    assert_int_equal(library_count, 2);
    assert_string_equal(libraries[0], "materials/base #1.mtl");
    sulfur_obj_destroy(obj);
}

static void test_malformed_and_limits(void **state)
{
    (void)state;
    struct invalid_case {
        const char *input;
        sulfur_status status;
        size_t line;
    } cases[] = {
        {"v NaN 0 0\n", SULFUR_STATUS_INVALID_ARGUMENT, 1},
        {"v 1e100 0 0\n", SULFUR_STATUS_INVALID_ARGUMENT, 1},
        {"v 1e+ 0 0\n", SULFUR_STATUS_INVALID_ARGUMENT, 1},
        {"v 0x1p0 0 0\n", SULFUR_STATUS_INVALID_ARGUMENT, 1},
        {"vn 0 0 0\n", SULFUR_STATUS_INVALID_ARGUMENT, 1},
        {"v 0 0 0\np -9223372036854775808\n", SULFUR_STATUS_INVALID_ARGUMENT, 2},
        {"v 0 0 0\np 4294967297\n", SULFUR_STATUS_INVALID_ARGUMENT, 2},
        {"v 0 0 0\np 0\n", SULFUR_STATUS_INVALID_ARGUMENT, 2},
        {"v 0 0 0\np 1/1\n", SULFUR_STATUS_INVALID_ARGUMENT, 2},
        {"v 0 0 0\nf 1///1 1 1\n", SULFUR_STATUS_INVALID_ARGUMENT, 2},
        {"v 0 0 0\np 1 \\", SULFUR_STATUS_INVALID_ARGUMENT, 2},
        {"v 0 0 0\nv 1 0 0\nv 2 0 0\nf 1 2 3\n", SULFUR_STATUS_INVALID_RANGE, 4},
        {"v 0 0 0\nv 1 0 0\nv 1 1 1\nv 0 1 0\nf 1 2 3 4\n", SULFUR_STATUS_INVALID_RANGE, 5},
        {"curv 0 1 1 2 3\n", SULFUR_STATUS_UNSUPPORTED, 1},
        {"csh forbidden\n", SULFUR_STATUS_UNSUPPORTED, 1},
    };
    sulfur_obj *obj = NULL;
    sulfur_obj_diagnostic diagnostic;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        assert_int_equal(sulfur_obj_load_string(cases[i].input, "bad.obj", NULL, &diagnostic, &obj), cases[i].status);
        assert_null(obj);
        assert_string_equal(diagnostic.file, "bad.obj");
        assert_int_equal(diagnostic.line, cases[i].line);
        assert_true(diagnostic.reason[0] != '\0');
    }
    const char nul[] = "v 0 0 0\0\np 1";
    assert_int_equal(sulfur_obj_load_memory(nul, sizeof(nul) - 1, NULL, NULL, NULL, &obj), SULFUR_STATUS_INVALID_RANGE);
    sulfur_obj_configuration config;
    sulfur_obj_configuration_default(&config);
    config.allow_nonplanar_polygons = true;
    const char warped[] = "s 4\nv 0 0 0\nv 1 0 0\nv 1 1 1\nv 0 1 0\nf 1 2 3 4\n";
    assert_int_equal(sulfur_obj_load_string(warped, NULL, &config, NULL, &obj), SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_asset *surface = sulfur_obj_get_mesh(obj);
    assert_int_equal(surface->index_count,6);
    assert_int_equal(surface->vertex_count,4);
    assert_float_equal(surface->bounds.box.max.z,1,1e-6);
    sulfur_obj_destroy(obj);
    obj = NULL;
    sulfur_obj_configuration_default(&config);
    config.max_source_bytes = sizeof(triangle) - 2;
    assert_int_equal(sulfur_obj_load_string(triangle, NULL, &config, NULL, &obj), SULFUR_STATUS_INVALID_RANGE);
    sulfur_obj_configuration_default(&config);
    config.max_vertices = 2;
    assert_int_equal(sulfur_obj_load_string(triangle, NULL, &config, NULL, &obj), SULFUR_STATUS_INVALID_RANGE);
    sulfur_obj_configuration_default(&config);
    config.max_face_vertices = 2;
    assert_int_equal(sulfur_obj_load_string(triangle, NULL, &config, NULL, &obj), SULFUR_STATUS_INVALID_RANGE);
    sulfur_obj_configuration_default(&config);
    config.max_retained_bytes = 64;
    assert_int_equal(sulfur_obj_load_string(triangle, NULL, &config, NULL, &obj), SULFUR_STATUS_INVALID_RANGE);
    const char malformed[] = "newmtl one\nKd .2 xyz .2\n";
    assert_int_equal(sulfur_mtl_load_memory(malformed, sizeof(malformed) - 1, "bad.mtl", NULL, &diagnostic, &obj),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(diagnostic.line, 2);
}

static void write_file(const char *path, const char *data)
{
    FILE *file = fopen(path, "wb");
    assert_non_null(file);
    assert_true(fputs(data, file) >= 0);
    assert_int_equal(fclose(file), 0);
}

static sulfur_status resolve_local_texture(const char *source, const char *reference, size_t limit, void *user,
    sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    (void)location;
    assert_string_equal(source, (const char *)user);
    assert_string_equal(reference, "obj-fixture://storage/texture.bmp");
    if (limit < sizeof(pixel_bmp)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *resource = (sulfur_asset_resource){.data = pixel_bmp, .size = sizeof(pixel_bmp)};
    return SULFUR_STATUS_SUCCESS;
}

static void test_file_boundary(void **state)
{
    (void)state;
    char directory[] = "/tmp/sulfur-obj-test-XXXXXX";
    assert_non_null(mkdtemp(directory));
    char model[128], library[128], link_path[128];
    snprintf(model, sizeof(model), "%s/model.obj", directory);
    snprintf(library, sizeof(library), "%s/good.mtl", directory);
    snprintf(link_path, sizeof(link_path), "%s/link.mtl", directory);
    write_file(library, "newmtl green\nKd 0 1 0\n");
    write_file(model, "mtllib good.mtl\nv 1 2 3\nusemtl green\np 1\n");
    assert_int_equal(symlink(library, link_path), 0);
    sulfur_obj_configuration config;
    sulfur_obj_configuration_default(&config);
    config.asset_root = directory;
    sulfur_obj_diagnostic diagnostic;
    sulfur_obj *obj = NULL;
    assert_int_equal(sulfur_obj_load_file(model, &config, &diagnostic, &obj), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_obj_get_mesh(obj)->material_count, 1);
    sulfur_obj_destroy(obj);
    assert_int_equal(sulfur_mtl_load_file(library, &config, &diagnostic, &obj), SULFUR_STATUS_SUCCESS);
    assert_float_equal(sulfur_obj_get_mesh(obj)->materials[0].diffuse.y, 1.f, 1e-6);
    sulfur_obj_destroy(obj);
    write_file(model, "mtllib ../escape.mtl\nv 1 2 3\np 1\n");
    assert_int_equal(sulfur_obj_load_file(model, &config, &diagnostic, &obj), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(diagnostic.line, 1);
    write_file(model, "mtllib https://example.invalid/sample.mtl\nv 1 2 3\np 1\n");
    assert_int_equal(sulfur_obj_load_file(model, &config, &diagnostic, &obj), SULFUR_STATUS_INVALID_ARGUMENT);
    write_file(model, "mtllib link.mtl\nv 1 2 3\np 1\n");
    assert_int_equal(sulfur_obj_load_file(model, &config, &diagnostic, &obj), SULFUR_STATUS_TRANSFER_FAILED);
    assert_null(obj);
    write_file(library, "newmtl green\nmap_Kd obj-fixture://storage/texture.bmp\n");
    write_file(model, "mtllib good.mtl\nv 1 2 3\nusemtl green\np 1\n");
    assert_int_equal(sulfur_asset_provider_register("obj-fixture", resolve_local_texture, library), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_obj_load_file(model, &config, &diagnostic, &obj), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_obj_get_mesh(obj)->image_count, 1U);
    sulfur_obj_destroy(obj);
    assert_int_equal(sulfur_asset_provider_unregister("obj-fixture"), SULFUR_STATUS_SUCCESS);
    assert_int_equal(unlink(link_path), 0);
    assert_int_equal(unlink(library), 0);
    assert_int_equal(unlink(model), 0);
    assert_int_equal(rmdir(directory), 0);
}

static sulfur_status resolve_maps(const char *path, size_t maximum, void *user, sulfur_obj_resource *resource)
{
    size_t *requests = user;
    ++*requests;
    if (strcmp(path,"assets/maps/shared image.bmp") != 0) return SULFUR_STATUS_TRANSFER_FAILED;
    if (maximum < sizeof(pixel_bmp)) return SULFUR_STATUS_INVALID_RANGE;
    *resource = (sulfur_obj_resource){.data=pixel_bmp,.size=sizeof(pixel_bmp)};
    return SULFUR_STATUS_SUCCESS;
}

static void test_additional_material_maps(void **state)
{
    (void)state;
    const char source[] =
        "newmtl Traditional\nillum 2\n"
        "map_Ka -o -.25 .2 .3 -s 2 1 4 -texres 256 -blendu off -blendv on ../maps/shared image.bmp\n"
        "map_Kd ../maps/shared image.bmp\n"
        "map_Ks -clamp on -mm -.1 1.1 ../maps/shared image.bmp\n"
        "map_Ns -imfchan g ../maps/shared image.bmp\n"
        "map_Ke ../maps/shared image.bmp\nmap_d -imfchan m ../maps/shared image.bmp\n"
        "map_Bump -bm -2 -imfchan b ../maps/shared image.bmp\n"
        "norm -bm .6 -o .1 ../maps/shared image.bmp\n"
        "disp -bm .25 ../maps/shared image.bmp\n"
        "refl -type sphere -mm .1 .8 ../maps/shared image.bmp\n"
        "refl -type cube_top ../maps/shared image.bmp\n"
        "newmtl PBR\nmap_Pm -imfchan r ../maps/shared image.bmp\nillum 2\nPm .75\n"
        "map_Pr -imfchan g -s 3 2 ../maps/shared image.bmp\nPr .55\n"
        "newmtl Defaults\nmap_Pm ../maps/shared image.bmp\n";
    sulfur_obj_configuration config;
    sulfur_obj_configuration_default(&config);
    size_t requests = 0U;
    config.resolve = resolve_maps;
    config.resolve_user = &requests;
    sulfur_obj *library = NULL;
    sulfur_obj_diagnostic diagnostic;
    assert_int_equal(sulfur_mtl_load_memory(source,sizeof(source)-1U,"assets/materials/test.mtl",&config,&diagnostic,&library),
        SULFUR_STATUS_SUCCESS);
    const sulfur_mesh_asset *asset = sulfur_obj_get_mesh(library);
    assert_int_equal(asset->material_count,3U);
    assert_int_equal(asset->image_count,1U);
    assert_int_equal(requests,1U);
    const sulfur_mesh_material *trad = &asset->materials[0];
    assert_int_equal(trad->shading,SULFUR_MESH_SHADING_SPECULAR);
    assert_int_equal(trad->ambient_map.requested_resolution,256U);
    assert_true(trad->ambient_map.options & SULFUR_MESH_MAP_NEAREST_U);
    assert_false(trad->ambient_map.options & SULFUR_MESH_MAP_NEAREST_V);
    assert_float_equal(trad->ambient_map.offset.x,-.25f,.00001f);
    assert_float_equal(trad->ambient_map.depth_offset,.3f,.00001f);
    assert_float_equal(trad->ambient_map.depth_scale,4.f,.00001f);
    assert_true(trad->specular_map.clamp);
    assert_float_equal(trad->specular_map.value_base,-.1f,.00001f);
    assert_float_equal(trad->specular_map.value_gain,1.1f,.00001f);
    assert_int_equal(trad->shininess_map.channel,SULFUR_MESH_MAP_GREEN);
    assert_int_equal(trad->opacity_map.channel,SULFUR_MESH_MAP_ALPHA);
    assert_float_equal(trad->bump_map.strength,-2.f,.00001f);
    assert_float_equal(trad->normal_map.strength,.6f,.00001f);
    assert_float_equal(trad->displacement_map.strength,.25f,.00001f);
    assert_int_equal(trad->ambient_map.image,trad->bump_map.image);
    assert_int_equal(trad->diffuse_map.image,trad->displacement_map.image);
    assert_int_equal(trad->emissive_map.image,trad->normal_map.image);
    assert_int_equal(trad->reflection_maps[SULFUR_MESH_REFLECTION_CUBE_TOP].image,0U);
    assert_int_equal(trad->reflection_maps[SULFUR_MESH_REFLECTION_CUBE_LEFT].image,UINT32_MAX);
    assert_string_equal(trad->reflection_maps[SULFUR_MESH_REFLECTION_SPHERE].path,"assets/maps/shared image.bmp");
    const sulfur_mesh_material *pbr = &asset->materials[1];
    assert_int_equal(pbr->shading,SULFUR_MESH_SHADING_PBR);
    assert_float_equal(pbr->pbr.metallic,.75f,.00001f);
    assert_float_equal(pbr->pbr.roughness,.55f,.00001f);
    assert_int_equal(pbr->pbr.roughness_map.image,pbr->pbr.metallic_map.image);
    assert_float_equal(asset->materials[2].pbr.metallic,1.f,.00001f);
    sulfur_obj_destroy(library);

    const char bad[] = "newmtl Bad\nmap_Ka -type sphere a.bmp\n";
    assert_int_equal(sulfur_mtl_load_memory(bad,sizeof(bad)-1U,"assets/materials/bad.mtl",&config,&diagnostic,&library),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(diagnostic.line,2U);
    assert_null(library);
    const char missing[] = "newmtl Missing\nKa 1 1 1\nmap_Ka ../maps/missing.bmp\n";
    assert_int_equal(sulfur_mtl_load_memory(missing,sizeof(missing)-1U,"assets/materials/bad.mtl",&config,&diagnostic,&library),
        SULFUR_STATUS_TRANSFER_FAILED);
    assert_int_equal(diagnostic.line,3U);
    assert_string_equal(diagnostic.file,"assets/materials/bad.mtl");
    config.load_textures = false;
    assert_int_equal(sulfur_mtl_load_memory(missing,sizeof(missing)-1U,"assets/materials/bad.mtl",&config,&diagnostic,&library),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_obj_get_mesh(library)->materials[0].ambient_map.image,UINT32_MAX);
    sulfur_obj_destroy(library);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_geometry),
        cmocka_unit_test(test_smoothing_and_deduplication),
        cmocka_unit_test(test_materials_and_resolver),
        cmocka_unit_test(test_additional_material_maps),
        cmocka_unit_test(test_malformed_and_limits),
        cmocka_unit_test(test_file_boundary),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
