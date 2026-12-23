#undef NDEBUG

#include <sulfur/animation.h>
#include <sulfur/format/gltf.h>
#include <sulfur/format/model.h>
#include <sulfur/graphics_scene.h>
#include <sulfur/format/mesh.h>

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static sulfur_status resolve(const char *source, const char *reference, size_t max, void *user,
    sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    static const uint8_t bytes[] = {0x78, 0x56, 0x34, 0xf2};
    (void)user;
    if (strcmp(source, "https://example.invalid/scene.gltf") != 0 || strcmp(reference, "values.bin") != 0 ||
        max < sizeof(bytes)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *resource = (sulfur_asset_resource){bytes, sizeof(bytes), NULL, NULL};
    *location = (sulfur_asset_location){.effective = "https://example.invalid/values.bin"};
    return SULFUR_STATUS_SUCCESS;
}

static bool inspect(const void *source, size_t bytes, const sulfur_gltf_configuration *config, sulfur_gltf_format format,
    uint32_t expected)
{
    sulfur_gltf_document *document = NULL;
    sulfur_gltf_diagnostic diagnostic;
    sulfur_status status = sulfur_gltf_document_load_memory(source, bytes, "https://example.invalid/scene.gltf",
        config, &diagnostic, &document);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "%s\n", diagnostic.asset.reason);
        return false;
    }
    sulfur_gltf_buffer_information buffer;
    uint32_t value;
    const sulfur_gltf_information *info = sulfur_gltf_get_information(document);
    const bool valid = info->format == format && strcmp(info->version, "2.0") == 0 &&
        info->counts[SULFUR_GLTF_BUFFER] == 1 && sulfur_gltf_get_buffer(document, 0, &buffer) == SULFUR_STATUS_SUCCESS &&
        buffer.data != NULL && buffer.size == 4 && sulfur_gltf_accessor_read_u32(document, 0, 0, 1, &value, 1) ==
        SULFUR_STATUS_SUCCESS && value == expected;
    sulfur_gltf_document_destroy(document);
    return valid;
}

static void put_u32(uint8_t *out, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i) {
        out[i] = (uint8_t)(value >> (8U * i));
    }
}

static bool build_mesh(void)
{
    const char json[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"accessors\":[{\"count\":1,\"componentType\":5126,\"type\":\"VEC3\",\"min\":[0,0,0],\"max\":[0,0,0]}],"
        "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"mode\":0}]}]}";
    sulfur_gltf_document *document = NULL;
    if (sulfur_gltf_document_load_memory(json, strlen(json), NULL, NULL, NULL, &document) != SULFUR_STATUS_SUCCESS) {
        return false;
    }
    sulfur_mesh *mesh = NULL;
    const sulfur_status status = sulfur_gltf_build_mesh(document, 0, NULL, NULL, &mesh);
    sulfur_gltf_document_destroy(document);
    const sulfur_mesh_asset *asset = sulfur_mesh_view(mesh);
    const bool valid = status == SULFUR_STATUS_SUCCESS && asset->index_count == 1 &&
        asset->section_count == 1 && asset->sections[0].topology == SULFUR_MESH_POINTS;
    sulfur_mesh_destroy(mesh);
    return valid;
}

static void render_common_model(void)
{
    const char json[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"extensionsUsed\":[\"KHR_lights_punctual\"],"
        "\"extensions\":{\"KHR_lights_punctual\":{\"lights\":[{\"type\":\"directional\",\"intensity\":3},"
        "{\"type\":\"point\",\"range\":4,\"intensity\":0},{\"type\":\"spot\",\"range\":6,\"intensity\":0,\"spot\":{}}]}},"
        "\"cameras\":[{\"type\":\"orthographic\",\"orthographic\":{\"xmag\":-1,\"ymag\":1,\"znear\":0,\"zfar\":10}}],"
        "\"buffers\":[{\"byteLength\":81,\"uri\":\"data:application/octet-stream;base64,"
        "AACAvq5HYb4AAAAAAACAPq5HYb4AAAAAAAAAAK5HYT4AAAAAmpmZvuF6lD4AAAAAmpmZPuF6lD4AAAAAAAAAAJqZmb4AAAAAAAECAAMEAAAF\"}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteLength\":72},{\"buffer\":0,\"byteOffset\":72,\"byteLength\":9}],"
        "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":6,\"type\":\"VEC3\","
        "\"min\":[-0.3,-0.3,0],\"max\":[0.3,0.29,0]},"
        "{\"bufferView\":1,\"componentType\":5121,\"count\":3,\"type\":\"SCALAR\"},"
        "{\"bufferView\":1,\"byteOffset\":4,\"componentType\":5121,\"count\":2,\"type\":\"SCALAR\"},"
        "{\"bufferView\":1,\"byteOffset\":8,\"componentType\":5121,\"count\":1,\"type\":\"SCALAR\"}],"
        "\"materials\":[{\"pbrMetallicRoughness\":{\"metallicFactor\":0}}],"
        "\"meshes\":[{\"primitives\":[{\"material\":0,\"indices\":1,\"attributes\":{\"POSITION\":0}},"
        "{\"indices\":2,\"mode\":1,\"attributes\":{\"POSITION\":0}},"
        "{\"indices\":3,\"mode\":0,\"attributes\":{\"POSITION\":0}}]}],"
        "\"nodes\":[{\"translation\":[-0.45,0,0],\"children\":[1]},"
        "{\"mesh\":0},{\"mesh\":0,\"translation\":[0.45,0,0],\"scale\":[-1,1,1]},"
        "{\"camera\":0,\"translation\":[0,0,2],\"extensions\":{\"KHR_lights_punctual\":{\"light\":0}}},"
        "{\"translation\":[1,2,3],\"scale\":[3,2,1],\"children\":[6],"
        "\"extensions\":{\"KHR_lights_punctual\":{\"light\":1}}},"
        "{},{\"rotation\":[0,0.38268343,0,0.92387953],\"translation\":[1,0,0],"
        "\"extensions\":{\"KHR_lights_punctual\":{\"light\":2}}}],"
        "\"scenes\":[{\"nodes\":[0,2,3,4,5]}]}";
    const size_t padded = ((sizeof(json)-1)+3) & ~(size_t)3;
    uint8_t glb[20+sizeof(json)+3];
    memcpy(glb,"glTF",4);
    put_u32(glb+4,2);
    put_u32(glb+8,(uint32_t)(20+padded));
    put_u32(glb+12,(uint32_t)padded);
    memcpy(glb+16,"JSON",4);
    memset(glb+20,' ',padded);
    memcpy(glb+20,json,sizeof(json)-1);
    sulfur_model *model;
    sulfur_model_diagnostic diagnostic;
    const sulfur_status status = sulfur_model_load_memory(glb,20+padded,NULL,NULL,&diagnostic,&model);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr,"glTF render fixture: %s\n",diagnostic.gltf.asset.reason);
    }
    assert(status == SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *scene = sulfur_model_get_scene(model);
    assert(scene->mesh_count == 1 && scene->node_count == 7 && scene->meshes[0].geometry.section_count == 3);
    sulfur_scene_instance *pose;
    assert(sulfur_scene_instance_create(scene,&pose) == SULFUR_STATUS_SUCCESS);
    sulfur_model_destroy(model);
    assert(sulfur_scene_instance_update(pose) == SULFUR_STATUS_SUCCESS);
    sulfur_aabbd left, right;
    assert(sulfur_scene_instance_get_bounds(pose,1,&left) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_instance_get_bounds(pose,2,&right) == SULFUR_STATUS_SUCCESS);
    assert(left.max.x < 0. && right.min.x > 0.);
    sulfur_graphics_context *context;
    sulfur_graphics_target *target;
    sulfur_graphics_scene_renderer *renderer;
    enum { SIZE = 80 };
    uint8_t pixels[SIZE*SIZE*4];
    assert(sulfur_graphics_context_create(&context) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_offscreen_target_create(context,SIZE,SIZE,&target) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_scene_renderer_create(context,pose,&renderer) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_scene_renderer_prepare(renderer,SULFUR_DEFORMATION_CPU) == SULFUR_STATUS_SUCCESS);
    sulfur_graphics_light point, spot;
    assert(sulfur_graphics_scene_light_prepare(pose,4,UINT32_MAX,(sulfur_vec3d){0},&point) == SULFUR_STATUS_SUCCESS);
    assert(point.type == SULFUR_LIGHT_POINT && point.range == 4.f && !point.has_light_space);
    assert(point.position.x == 1.f && point.position.y == 2.f && point.position.z == 3.f);
    assert(sulfur_graphics_scene_light_prepare(pose,5,UINT32_MAX,(sulfur_vec3d){0},&spot) == SULFUR_STATUS_SUCCESS);
    assert(spot.type == SULFUR_LIGHT_SPOT && spot.range == 6.f && !spot.has_light_space);
    assert(spot.position.x == 4.f && spot.position.y == 2.f && spot.position.z == 3.f);
    assert(fabsf(spot.direction.x + .70710678f) < 1e-5f && fabsf(spot.direction.z + .70710678f) < 1e-5f);
    sulfur_graphics_scene_draw draw = {.depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK}};
    assert(sulfur_graphics_scene_camera_prepare(pose,3,1,&draw.camera) == SULFUR_STATUS_SUCCESS);
    assert(draw.camera.reverse_winding);
    assert(sulfur_graphics_begin(target,SIZE,SIZE,1) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_clear(target,(sulfur_graphics_color){0,0,0,1}) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_scene_renderer_draw(renderer,target,&draw) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_end(target) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_target_read_rgba8(target,pixels,sizeof(pixels)) == SULFUR_STATUS_SUCCESS);
    unsigned lit[2] = {0}, lines[2] = {0}, points[2] = {0};
    for (unsigned y = 0; y < SIZE; ++y) {
        for (unsigned x = 0; x < SIZE; ++x) {
            const uint8_t *p = &pixels[4*(y*SIZE+x)];
            const bool visible = p[0] != 0 || p[1] != 0 || p[2] != 0;
            const unsigned half = x >= SIZE/2;
            lit[half] += visible;
            lines[half] += visible && y >= 26 && y <= 30;
            points[half] += visible && y >= 50 && y <= 54;
        }
    }
    assert(lit[0] > 120 && lit[1] > 120);
    assert(lines[0] > 10 && lines[1] > 10);
    assert(points[0] != 0 && points[1] != 0);
    sulfur_graphics_scene_stats stats;
    assert(sulfur_graphics_scene_renderer_get_stats(renderer,&stats) == SULFUR_STATUS_SUCCESS);
    assert(stats.mesh_uploads == 1);
    assert(sulfur_graphics_scene_renderer_destroy(renderer) == SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target_destroy(target);
    sulfur_scene_instance_destroy(pose);
    assert(sulfur_graphics_context_destroy(context) == SULFUR_STATUS_SUCCESS);
}

static void render_instanced_gltf(void)
{
    static const char json[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"extensionsUsed\":[\"KHR_mesh_quantization\",\"EXT_meshopt_compression\",\"EXT_mesh_gpu_instancing\"],"
        "\"extensionsRequired\":[\"KHR_mesh_quantization\",\"EXT_meshopt_compression\",\"EXT_mesh_gpu_instancing\"],"
        "\"buffers\":[{\"byteLength\":57,\"uri\":\"data:application/octet-stream;base64,"
        "oAABPAAAAIA/AQwAAABnAQwAAACaAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAADgmtkAAAAA\"},"
        "{\"byteLength\":24},{\"byteLength\":24,\"uri\":\"data:application/octet-stream;base64,"
        "AAAAvwAAAAAAAAAAAAAAPwAAAAAAAAAA\"}],"
        "\"bufferViews\":[{\"buffer\":1,\"byteLength\":24,\"byteStride\":8,"
        "\"extensions\":{\"EXT_meshopt_compression\":{\"buffer\":0,\"byteLength\":57,\"byteStride\":8,\"count\":3,\"mode\":\"ATTRIBUTES\"}}},"
        "{\"buffer\":2,\"byteLength\":24}],"
        "\"accessors\":[{\"bufferView\":0,\"componentType\":5122,\"count\":3,\"type\":\"VEC3\",\"normalized\":true,"
        "\"min\":[-8192,-9830,0],\"max\":[8192,9830,0]},"
        "{\"bufferView\":1,\"componentType\":5126,\"count\":2,\"type\":\"VEC3\"}],"
        "\"materials\":[{\"doubleSided\":true,\"emissiveFactor\":[0.25,0.5,0.75]}],"
        "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"material\":0}]}],"
        "\"nodes\":[{\"mesh\":0,\"translation\":[0,0.1,0],\"extensions\":{"
        "\"EXT_mesh_gpu_instancing\":{\"attributes\":{\"TRANSLATION\":1}}}}],\"scenes\":[{\"nodes\":[0]}]}";
    sulfur_model *model = NULL;
    sulfur_model_diagnostic diagnostic;
    const sulfur_status status = sulfur_model_load_memory(json, sizeof(json) - 1, NULL, NULL, &diagnostic, &model);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Instanced glTF: %s\n", diagnostic.gltf.asset.reason);
    }
    assert(status == SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *asset = sulfur_model_get_scene(model);
    assert(asset->node_count == 3 && asset->mesh_count == 1 && asset->nodes[0].mesh == UINT32_MAX);
    assert(fabsf(asset->meshes[0].geometry.positions[0].x + 8192.f / 32767.f) < 1e-6f);
    sulfur_scene_instance *instance;
    assert(sulfur_scene_instance_create(asset, &instance) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_instance_update(instance) == SULFUR_STATUS_SUCCESS);
    sulfur_graphics_context *context;
    sulfur_graphics_target *target;
    sulfur_graphics_scene_renderer *renderer;
    sulfur_graphics_mesh *mesh;
    enum { SIZE = 64 };
    assert(sulfur_graphics_context_create(&context) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_offscreen_target_create(context, SIZE, SIZE, &target) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_scene_renderer_create(context, instance, &renderer) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_scene_renderer_prepare(renderer, SULFUR_DEFORMATION_AUTO) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_mesh_create(context, &asset->meshes[0].geometry, &mesh) == SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_draw scene_draw = {.camera.view = sulfur_transform_translation_f32((sulfur_vec3f){0,0,-2}),
        .depth = {.test = true, .write = true}};
    assert(sulfur_transform_orthographic_f32(-1, 1, -1, 1, .1f, 10, &scene_draw.camera.projection) == SULFUR_STATUS_SUCCESS);
    const sulfur_graphics_mesh_draw mesh_draw = {.view = scene_draw.camera.view, .projection = scene_draw.camera.projection,
        .depth = scene_draw.depth};
    const sulfur_mat4f models[] = {sulfur_transform_translation_f32((sulfur_vec3f){-.5f,.1f,0}),
        sulfur_transform_translation_f32((sulfur_vec3f){.5f,.1f,0})};
    uint8_t pixels[2][SIZE * SIZE * 4];
    for (unsigned i = 0; i < 2; ++i) {
        assert(sulfur_graphics_begin(target, SIZE, SIZE, 1) == SULFUR_STATUS_SUCCESS);
        assert(sulfur_graphics_clear(target, (sulfur_graphics_color){0,0,0,1}) == SULFUR_STATUS_SUCCESS);
        if (i == 0) {
            assert(sulfur_graphics_scene_renderer_draw(renderer, target, &scene_draw) == SULFUR_STATUS_SUCCESS);
            sulfur_graphics_scene_stats stats;
            assert(sulfur_graphics_scene_renderer_get_stats(renderer, &stats) == SULFUR_STATUS_SUCCESS);
            size_t mesh_draw_calls;
            assert(sulfur_graphics_scene_renderer_get_mesh_draw_calls(renderer, &mesh_draw_calls) == SULFUR_STATUS_SUCCESS);
            assert(stats.draw_sections == 2 && mesh_draw_calls == 1);
        } else {
            assert(sulfur_graphics_draw_mesh_instances(target, mesh, &mesh_draw, models, 2) == SULFUR_STATUS_SUCCESS);
        }
        assert(sulfur_graphics_end(target) == SULFUR_STATUS_SUCCESS);
        assert(sulfur_graphics_target_read_rgba8(target, pixels[i], sizeof(pixels[i])) == SULFUR_STATUS_SUCCESS);
    }
    unsigned visible[2] = {0};
    for (size_t i = 0; i < sizeof(pixels[0]); i += 4) {
        visible[(i / 4) % SIZE >= SIZE / 2] += pixels[0][i] != 0;
    }
    assert(visible[0] > 100 && visible[1] > 100 && memcmp(pixels[0], pixels[1], sizeof(pixels[0])) == 0);
    assert(sulfur_graphics_mesh_destroy(mesh) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_scene_renderer_destroy(renderer) == SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target_destroy(target);
    sulfur_scene_instance_destroy(instance);
    sulfur_model_destroy(model);
    assert(sulfur_graphics_context_destroy(context) == SULFUR_STATUS_SUCCESS);
}

static void render_animated_glb(void)
{
    static const char json[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"buffers\":[{\"byteLength\":516}],\"bufferViews\":["
        "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},{\"buffer\":0,\"byteOffset\":36,\"byteLength\":36},"
        "{\"buffer\":0,\"byteOffset\":72,\"byteLength\":48},{\"buffer\":0,\"byteOffset\":120,\"byteLength\":12},"
        "{\"buffer\":0,\"byteOffset\":132,\"byteLength\":12},{\"buffer\":0,\"byteOffset\":144,\"byteLength\":36},"
        "{\"buffer\":0,\"byteOffset\":180,\"byteLength\":36},{\"buffer\":0,\"byteOffset\":216,\"byteLength\":36},"
        "{\"buffer\":0,\"byteOffset\":252,\"byteLength\":64},{\"buffer\":0,\"byteOffset\":316,\"byteLength\":8},"
        "{\"buffer\":0,\"byteOffset\":324,\"byteLength\":24},{\"buffer\":0,\"byteOffset\":348,\"byteLength\":24},"
        "{\"buffer\":0,\"byteOffset\":372,\"byteLength\":96},{\"buffer\":0,\"byteOffset\":468,\"byteLength\":24},"
        "{\"buffer\":0,\"byteOffset\":492,\"byteLength\":24}],"
        "\"accessors\":["
        "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\",\"min\":[-0.7,-0.2,0],\"max\":[-0.3,0.2,0]},"
        "{\"bufferView\":1,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
        "{\"bufferView\":2,\"componentType\":5126,\"count\":3,\"type\":\"VEC4\"},"
        "{\"bufferView\":3,\"componentType\":5121,\"count\":3,\"type\":\"VEC4\"},"
        "{\"bufferView\":4,\"componentType\":5121,\"normalized\":true,\"count\":3,\"type\":\"VEC4\"},"
        "{\"bufferView\":5,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\",\"min\":[0.5,0,0],\"max\":[0.5,0,0]},"
        "{\"bufferView\":6,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
        "{\"bufferView\":7,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
        "{\"bufferView\":8,\"componentType\":5126,\"count\":1,\"type\":\"MAT4\"},"
        "{\"bufferView\":9,\"componentType\":5126,\"count\":2,\"type\":\"SCALAR\",\"min\":[0],\"max\":[2]},"
        "{\"bufferView\":10,\"componentType\":5126,\"count\":2,\"type\":\"VEC3\"},"
        "{\"bufferView\":11,\"componentType\":5126,\"count\":6,\"type\":\"SCALAR\"},"
        "{\"bufferView\":12,\"componentType\":5126,\"count\":6,\"type\":\"VEC4\"},"
        "{\"bufferView\":13,\"componentType\":5126,\"count\":2,\"type\":\"VEC3\"},"
        "{\"bufferView\":14,\"componentType\":5126,\"count\":3,\"type\":\"VEC2\"}],"
        "\"images\":[{\"uri\":\"data:image/png;base64,"
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR4nGN4sOABAATEAmHFEZW6AAAAAElFTkSuQmCC\"}],"
        "\"textures\":[{\"source\":0}],"
        "\"materials\":[{\"doubleSided\":true,\"emissiveFactor\":[0.1,0.1,0.1],\"normalTexture\":{\"index\":0},"
        "\"pbrMetallicRoughness\":{\"metallicFactor\":0}}],"
        "\"meshes\":[{\"weights\":[0.25],\"primitives\":[{\"material\":0,"
        "\"attributes\":{\"POSITION\":0,\"NORMAL\":1,\"TANGENT\":2,\"JOINTS_0\":3,\"WEIGHTS_0\":4,\"TEXCOORD_0\":14},"
        "\"targets\":[{\"POSITION\":5,\"NORMAL\":6,\"TANGENT\":7}]}]}],"
        "\"skins\":[{\"inverseBindMatrices\":8,\"skeleton\":1,\"joints\":[2]}],"
        "\"nodes\":[{\"mesh\":0,\"skin\":0,\"translation\":[0.1,0,0],\"scale\":[0,1,1]},"
        "{\"children\":[2]},{\"translation\":[0.15,0,0]},{\"mesh\":0,\"skin\":0,\"weights\":[-0.5]},{}],"
        "\"scenes\":[{\"nodes\":[0,1,3,4]}],"
        "\"animations\":[{\"name\":\"combined\",\"samplers\":[{\"input\":9,\"output\":10},"
        "{\"input\":9,\"output\":11,\"interpolation\":\"CUBICSPLINE\"},{\"input\":9,\"output\":12,\"interpolation\":\"CUBICSPLINE\"},"
        "{\"input\":9,\"output\":13,\"interpolation\":\"STEP\"}],\"channels\":["
        "{\"sampler\":0,\"target\":{\"node\":2,\"path\":\"translation\"}},"
        "{\"sampler\":1,\"target\":{\"node\":0,\"path\":\"weights\"}},"
        "{\"sampler\":2,\"target\":{\"node\":4,\"path\":\"rotation\"}},"
        "{\"sampler\":3,\"target\":{\"node\":4,\"path\":\"scale\"}}]}]}";
    enum { JSON_SIZE = (sizeof(json) + 2) & ~3U, BIN_SIZE = 516, SIZE = 64 };
    uint8_t glb[28 + JSON_SIZE + BIN_SIZE] = {0};
    memcpy(glb, "glTF", 4);
    put_u32(glb + 4, 2);
    put_u32(glb + 8, sizeof(glb));
    put_u32(glb + 12, JSON_SIZE);
    memcpy(glb + 16, "JSON", 4);
    memset(glb + 20, ' ', JSON_SIZE);
    memcpy(glb + 20, json, sizeof(json) - 1);
    put_u32(glb + 20 + JSON_SIZE, BIN_SIZE);
    memcpy(glb + 24 + JSON_SIZE, "BIN\0", 4);
    const float data[] = {
        -.7f,-.2f,0, -.3f,-.2f,0, -.5f,.2f,0,
        0,0,1, 0,0,1, 0,0,1,
        1,0,0,-1, 1,0,0,-1, 1,0,0,-1,
        0,0,0, 0,0,0,
        .5f,0,0, .5f,0,0, .5f,0,0,
        0,.6f,0, 0,.6f,0, 0,.6f,0,
        0,0,.8f, 0,0,.8f, 0,0,.8f,
        1,0,0,0, 0,1,0,0, 0,0,1,0, -.15f,0,0,1,
        0,2, .15f,0,0, .35f,0,0, 0,-1,0, 0,1.5f,0,
        0,0,0,0, 0,0,0,1, 0,0,4,0, 0,0,0,0, 0,0,0,1, 0,0,0,0,
        1,1,1, 2,2,2, 0,0, 1,0, .5f,1,
    };
    static_assert(sizeof(data) == BIN_SIZE);
    uint8_t *bin = glb + 28 + JSON_SIZE;
    for (size_t i = 0; i < sizeof(data) / sizeof(data[0]); ++i) {
        uint32_t value;
        memcpy(&value, &data[i], sizeof(value));
        put_u32(bin + 4 * i, value);
    }
    bin[132] = bin[136] = bin[140] = 255;

    sulfur_model *model;
    sulfur_model_diagnostic diagnostic;
    const sulfur_status status = sulfur_model_load_memory(glb, sizeof(glb), NULL, NULL, &diagnostic, &model);
    if (status != SULFUR_STATUS_SUCCESS) fprintf(stderr, "Animated GLB: %s\n", diagnostic.gltf.asset.reason);
    assert(status == SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *scene = sulfur_model_get_scene(model);
    assert(scene->clip_count == 1 && scene->mesh_count == 2);
    assert(scene->meshes[0].geometry.positions == scene->meshes[1].geometry.positions);
    assert(scene->meshes[0].skin == scene->meshes[1].skin);
    assert(scene->meshes[0].morphs[0].shapes == scene->meshes[1].morphs[0].shapes);
    sulfur_scene_instance *pose, *rest;
    assert(sulfur_scene_instance_create(scene, &pose) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_instance_create(scene, &rest) == SULFUR_STATUS_SUCCESS);
    sulfur_model_destroy(model);
    const sulfur_animation_clip *clip = scene->clips;
    assert(strcmp(clip->name, "combined") == 0 && clip->track_count == 4);
    sulfur_animation_playback playback = {.speed = 1, .loop = true};
    assert(sulfur_animation_playback_advance(clip, 3, &playback) == SULFUR_STATUS_SUCCESS && playback.time == 1);
    sulfur_vec4f value;
    assert(sulfur_animation_track_sample(&clip->tracks[2], playback.time, &value) == SULFUR_STATUS_SUCCESS);
    assert(fabsf(value.z - .70710678f) < 1e-5f && fabsf(value.w - .70710678f) < 1e-5f);
    assert(sulfur_animation_track_sample(&clip->tracks[3], playback.time, &value) == SULFUR_STATUS_SUCCESS && value.x == 1);
    const sulfur_animation_sample start = {.clip = clip}, end = {.clip = clip, .time = 2};
    assert(sulfur_animation_apply(pose, &start, &end, .5f) == SULFUR_STATUS_SUCCESS);
    float weight;
    assert(sulfur_scene_instance_get_morph(pose, 0, 0, &weight) == SULFUR_STATUS_SUCCESS && weight == .25f);
    assert(sulfur_scene_instance_get_morph(pose, 3, 0, &weight) == SULFUR_STATUS_SUCCESS && weight == -.5f);
    assert(sulfur_animation_apply(pose, &start, NULL, 0) == SULFUR_STATUS_SUCCESS);
    sulfur_vec3f positions[3], normals[3], tangents[3];
    assert(sulfur_scene_deform_cpu(pose, 0, positions, normals, tangents, 3) == SULFUR_STATUS_SUCCESS);
    assert(fabsf(positions[0].x + 1.3f) < 1e-5f && normals[0].y < 0 && tangents[0].z < 0);
    assert(sulfur_animation_apply(pose, &end, NULL, 0) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_scene_deform_cpu(pose, 0, positions, normals, tangents, 3) == SULFUR_STATUS_SUCCESS);
    assert(fabsf(positions[0].x - .15f) < 1e-5f && normals[0].y > 0 && tangents[0].z > 0);
    assert(sulfur_scene_instance_get_morph(rest, 0, 0, &weight) == SULFUR_STATUS_SUCCESS && weight == .25f);
    sulfur_scene_instance_destroy(rest);

    sulfur_graphics_context *context;
    sulfur_graphics_target *target;
    sulfur_graphics_scene_renderer *renderer;
    assert(sulfur_graphics_context_create(&context) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_offscreen_target_create(context, SIZE, SIZE, &target) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_scene_renderer_create(context, pose, &renderer) == SULFUR_STATUS_SUCCESS);
    const sulfur_graphics_light light = {.type = SULFUR_LIGHT_DIRECTIONAL,
        .direction = {-.4f,0,-.916515f}, .color = {1,1,1}, .intensity = 3, .enabled = true};
    sulfur_graphics_scene_draw draw = {.camera.view = sulfur_transform_translation_f32((sulfur_vec3f){0,0,-2}),
        .mesh_filter = 1, .depth = {.test = true, .write = true}, .additional_lights = &light,
        .additional_light_count = 1};
    assert(sulfur_transform_orthographic_f32(-1, 1, -1, 1, .1f, 10, &draw.camera.projection) == SULFUR_STATUS_SUCCESS);
    uint8_t cpu[SIZE * SIZE * 4], gpu[SIZE * SIZE * 4];
    for (unsigned i = 0; i < 2; ++i) {
        assert(sulfur_graphics_scene_renderer_prepare(renderer, i == 0 ? SULFUR_DEFORMATION_CPU :
            SULFUR_DEFORMATION_VULKAN) == SULFUR_STATUS_SUCCESS);
        assert(sulfur_graphics_begin(target, SIZE, SIZE, 1) == SULFUR_STATUS_SUCCESS);
        assert(sulfur_graphics_clear(target, (sulfur_graphics_color){0,0,0,1}) == SULFUR_STATUS_SUCCESS);
        assert(sulfur_graphics_scene_renderer_draw(renderer, target, &draw) == SULFUR_STATUS_SUCCESS);
        sulfur_graphics_scene_stats stats;
        assert(sulfur_graphics_scene_renderer_get_stats(renderer, &stats) == SULFUR_STATUS_SUCCESS);
        assert(stats.draw_sections == 1 && stats.deformers == 2);
        assert(sulfur_graphics_scene_renderer_destroy(renderer) == SULFUR_STATUS_RESOURCE_BUSY);
        assert(sulfur_graphics_end(target) == SULFUR_STATUS_SUCCESS);
        if (i == 1) {
            assert(sulfur_graphics_scene_renderer_destroy(renderer) == SULFUR_STATUS_SUCCESS);
        }
        assert(sulfur_graphics_target_read_rgba8(target, i == 0 ? cpu : gpu, sizeof(cpu)) == SULFUR_STATUS_SUCCESS);
    }
    unsigned visible = 0;
    for (size_t i = 0; i < sizeof(gpu); i += 4) {
        if (gpu[i] == 0 && gpu[i + 1] == 0 && gpu[i + 2] == 0) continue;
        assert((i / 4) % SIZE >= SIZE / 2);
        ++visible;
    }
    if (visible <= 50 || memcmp(cpu, gpu, sizeof(cpu)) != 0) {
        fprintf(stderr, "Animated GLB pixels: %u visible, comparison %d\n", visible, memcmp(cpu, gpu, sizeof(cpu)));
    }
    assert(visible > 50 && memcmp(cpu, gpu, sizeof(cpu)) == 0);
    sulfur_graphics_target_destroy(target);
    sulfur_scene_instance_destroy(pose);
    assert(sulfur_graphics_context_destroy(context) == SULFUR_STATUS_SUCCESS);
}

static const uint8_t palette_png[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
    0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x05,
    0x08, 0x06, 0x00, 0x00, 0x00, 0x80, 0x71, 0x56, 0xa2, 0x00, 0x00, 0x00,
    0x04, 0x67, 0x41, 0x4d, 0x41, 0x00, 0x01, 0x86, 0xa0, 0x31, 0xe8, 0x96,
    0x5f, 0x00, 0x00, 0x00, 0x19, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63,
    0x68, 0x60, 0x60, 0x70, 0x60, 0xf8, 0x0f, 0xc5, 0x28, 0x1c, 0x06, 0x86,
    0xff, 0x70, 0x80, 0x9b, 0x03, 0x00, 0x77, 0xb9, 0x24, 0x5f, 0x42, 0x1c,
    0x47, 0x90, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42,
    0x60, 0x82,
};

static const uint8_t checker_png[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
    0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x3f, 0x00, 0x00, 0x00, 0x2f,
    0x08, 0x06, 0x00, 0x00, 0x00, 0x54, 0x89, 0x12, 0x44, 0x00, 0x00, 0x00,
    0x04, 0x67, 0x41, 0x4d, 0x41, 0x00, 0x01, 0x86, 0xa0, 0x31, 0xe8, 0x96,
    0x5f, 0x00, 0x00, 0x00, 0x88, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0xed,
    0xd1, 0xb1, 0x09, 0xc0, 0x00, 0x10, 0xc3, 0x40, 0xef, 0xbf, 0x74, 0x42,
    0x96, 0xd0, 0x0b, 0x22, 0x37, 0xd7, 0x0a, 0xbc, 0x6d, 0xcf, 0xb7, 0x3f,
    0xba, 0xeb, 0x80, 0x63, 0xcf, 0x03, 0xce, 0xec, 0x79, 0x49, 0x08, 0x6e,
    0xcf, 0x4b, 0x42, 0x70, 0x7b, 0x5e, 0x12, 0x82, 0xdb, 0xf3, 0x92, 0x10,
    0xdc, 0x9e, 0x97, 0x84, 0xe0, 0xf6, 0xbc, 0x24, 0x04, 0xb7, 0xe7, 0x25,
    0x21, 0xb8, 0x3d, 0x2f, 0x09, 0xc1, 0xed, 0x79, 0x49, 0x08, 0x6e, 0xcf,
    0x4b, 0x42, 0x70, 0x7b, 0x5e, 0x12, 0x82, 0xdb, 0xf3, 0x92, 0x10, 0xdc,
    0x9e, 0x97, 0x84, 0xe0, 0xf6, 0xbc, 0x24, 0x04, 0xb7, 0xe7, 0x25, 0x21,
    0xb8, 0x3d, 0x2f, 0x09, 0xc1, 0xed, 0x79, 0x49, 0x08, 0x6e, 0xcf, 0x4b,
    0x42, 0x70, 0x7b, 0x5e, 0x12, 0x82, 0xdb, 0xf3, 0x92, 0x10, 0xdc, 0x9e,
    0x97, 0x84, 0xe0, 0xf6, 0xbc, 0x24, 0x04, 0xf7, 0x05, 0xa3, 0x9f, 0xcd,
    0xbc, 0x0f, 0xe4, 0xfd, 0xbd, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e,
    0x44, 0xae, 0x42, 0x60, 0x82,
};

struct texture_fixture {
    const uint8_t *bytes;
    size_t size;
    unsigned requests, releases;
};

static void release_fixture(const void *bytes, void *user)
{
    struct texture_fixture *fixture = user;
    assert(bytes == fixture->bytes);
    ++fixture->releases;
}

static sulfur_status resolve_fixture(const char *source, const char *reference, size_t max, void *user,
    sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    struct texture_fixture *fixture = user;
    ++fixture->requests;
    assert(strcmp(source, "https://example.invalid/phase3.gltf") == 0);
    assert(strcmp(reference, "texture.jpg") == 0);
    if (max < fixture->size) return SULFUR_STATUS_INVALID_RANGE;
    *resource = (sulfur_asset_resource){fixture->bytes, fixture->size, release_fixture, fixture};
    *location = (sulfur_asset_location){.resolved = "https://example.invalid/texture.jpg",
        .effective = "https://example.invalid/assets/texture.jpg"};
    return SULFUR_STATUS_SUCCESS;
}

enum { MATERIAL_SIZE = 64 };

static void draw_material_frame_with_environment(sulfur_graphics_scene_renderer *renderer, sulfur_graphics_target *target,
    const sulfur_graphics_light *light, sulfur_graphics_environment *environment)
{
    assert(sulfur_graphics_scene_renderer_prepare(renderer, SULFUR_DEFORMATION_CPU) == SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_draw draw = {.camera.view = sulfur_transform_translation_f32((sulfur_vec3f){0, 0, -2}),
        .depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK},
        .additional_lights = light, .additional_light_count = light != NULL, .prepared_environment = environment};
    assert(sulfur_transform_orthographic_f32(-1, 1, -1, 1, .1f, 10, &draw.camera.projection) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_begin(target, MATERIAL_SIZE, MATERIAL_SIZE, 1) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_clear(target, (sulfur_graphics_color){0, 0, 0, 1}) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_scene_renderer_draw(renderer, target, &draw) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_end(target) == SULFUR_STATUS_SUCCESS);
    sulfur_graphics_scene_stats stats;
    assert(sulfur_graphics_scene_renderer_get_stats(renderer, &stats) == SULFUR_STATUS_SUCCESS);
    assert(stats.mesh_uploads == 1);
}

static void draw_material_frame(sulfur_graphics_scene_renderer *renderer, sulfur_graphics_target *target,
    const sulfur_graphics_light *light)
{
    draw_material_frame_with_environment(renderer, target, light, NULL);
}

static void render_material_frame(sulfur_graphics_scene_renderer *renderer, sulfur_graphics_target *target,
    const sulfur_graphics_light *light, uint8_t pixels[static MATERIAL_SIZE * MATERIAL_SIZE * 4])
{
    draw_material_frame(renderer, target, light);
    assert(sulfur_graphics_target_read_rgba8(target, pixels, MATERIAL_SIZE * MATERIAL_SIZE * 4) == SULFUR_STATUS_SUCCESS);
}

static void render_material(sulfur_graphics_context *context, sulfur_graphics_target *target, sulfur_model *model,
    const sulfur_graphics_light *light, uint8_t pixels[static MATERIAL_SIZE * MATERIAL_SIZE * 4])
{
    sulfur_scene_instance *instance;
    sulfur_graphics_scene_renderer *renderer;
    assert(sulfur_scene_instance_create(sulfur_model_get_scene(model), &instance) == SULFUR_STATUS_SUCCESS);
    sulfur_model_destroy(model);
    assert(sulfur_scene_instance_update(instance) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_scene_renderer_create(context, instance, &renderer) == SULFUR_STATUS_SUCCESS);
    render_material_frame(renderer, target, light, pixels);
    assert(sulfur_graphics_scene_renderer_destroy(renderer) == SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance_destroy(instance);
}

static const uint8_t palette_webp[] = {
    0x52,0x49,0x46,0x46,0x30,0x00,0x00,0x00,0x57,0x45,0x42,0x50,0x56,0x50,0x38,0x4c,
    0x23,0x00,0x00,0x00,0x2f,0x02,0x00,0x01,0x10,0x1f,0x20,0x10,0x48,0xde,0x1f,0x3a,
    0x0d,0x01,0x41,0x61,0x7a,0xcf,0xcd,0xbf,0x40,0x20,0x09,0x6d,0xf3,0xd5,0x42,0x1a,
    0xb9,0xc1,0xfa,0x44,0xf4,0x3f,0x38,0x00,
};

static const uint8_t palette_basis[222] = {
    0xab,'K','T','X',' ','2','0',0xbb,13,10,26,10,
    [16] = 1, [20] = 4, [24] = 4, [36] = 1, [40] = 2, [44] = 2,
    [48] = 128, [52] = 44,
    [80] = 197, [88] = 25, [96] = 16, [104] = 172, [112] = 25, [120] = 16,
    [128] = 44, [136] = 2, [138] = 40, [140] = 166,1,2, [144] = 3,3, [148] = 16,
    [158] = 127,3, [168] = 255,255,255,255,
    [172] = 0x28,0xb5,0x2f,0xfd,0x20,0x10,0x81,0,0,0x0f,0,0,0,0xfe,1,0,0xfe,1,0xfe,1,0x10,1,0,0,0,
    [197] = 0x28,0xb5,0x2f,0xfd,0x20,0x10,0x81,0,0,0x57,0xc4,0xd4,0x5c,0x15,
};

enum { FIXTURE_CHECKER = 1, FIXTURE_REQUIRED = 2, FIXTURE_MISSING_UV = 4, FIXTURE_PBR = 8, FIXTURE_TANGENT = 16,
    FIXTURE_WEBP = 32, FIXTURE_BASIS = 64, FIXTURE_IMAGE_BUDGET = 128, FIXTURE_VARIANTS = 256, FIXTURE_EMISSIVE = 512 };

static sulfur_status textured_model(const char *coverage, unsigned min_filter, unsigned wrap, unsigned flags,
    struct texture_fixture *external, sulfur_model **model,
    sulfur_model_diagnostic *diagnostic)
{
    const bool checker = (flags & FIXTURE_CHECKER) != 0, pbr = (flags & FIXTURE_PBR) != 0;
    const bool webp = (flags & FIXTURE_WEBP) != 0, basis = (flags & FIXTURE_BASIS) != 0;
    const bool variants = (flags & FIXTURE_VARIANTS) != 0;
    const bool emissive = (flags & FIXTURE_EMISSIVE) != 0;
    const uint8_t *image = basis ? palette_basis : webp ? palette_webp : checker ? checker_png : palette_png;
    const size_t image_size = basis ? sizeof(palette_basis) : webp ? sizeof(palette_webp) :
        checker ? sizeof(checker_png) : sizeof(palette_png);
    const char *texture_source = basis ? "\"extensions\":{\"KHR_texture_basisu\":{\"source\":0}}" :
        webp ? "\"extensions\":{\"EXT_texture_webp\":{\"source\":0}}" : "\"source\":0";
    const float span = checker ? 256.f : 0.f;
    const float vertices[] = {
        -.9f, -.9f, 0, .9f, -.9f, 0, 0, .9f, 0,
        .02f, .02f, .15f, .02f, .02f, .15f,
        .25f, .1f, .25f + span, .1f, .25f + span / 2, .1f + span,
        .25f, .25f, .25f, .8f, .25f, .25f, .25f, .8f, .25f, .25f, .25f, .8f,
        0, 0, 1, 0, 0, 1, 0, 0, 1,
        1, 0, 0, -1, 1, 0, 0, -1, 1, 0, 0, -1,
    };
    char json[4096];
    const int written = snprintf(json, sizeof(json),
        "{\"asset\":{\"version\":\"2.0\"},"
        "\"extensionsUsed\":[\"KHR_texture_transform\",\"KHR_materials_unlit\"%s%s%s],%s%s"
        "\"buffers\":[{\"byteLength\":%zu}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteLength\":36},{\"buffer\":0,\"byteOffset\":36,\"byteLength\":24},"
        "{\"buffer\":0,\"byteOffset\":60,\"byteLength\":24},{\"buffer\":0,\"byteOffset\":84,\"byteLength\":48},"
        "{\"buffer\":0,\"byteOffset\":132,\"byteLength\":36},{\"buffer\":0,\"byteOffset\":168,\"byteLength\":48},"
        "{\"buffer\":0,\"byteOffset\":216,\"byteLength\":%zu}],"
        "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"type\":\"VEC3\",\"count\":3,"
        "\"min\":[-0.9,-0.9,0],\"max\":[0.9,0.9,0]},"
        "{\"bufferView\":1,\"componentType\":5126,\"type\":\"VEC2\",\"count\":3},"
        "{\"bufferView\":2,\"componentType\":5126,\"type\":\"VEC2\",\"count\":3},"
        "{\"bufferView\":3,\"componentType\":5126,\"type\":\"VEC4\",\"count\":3},"
        "{\"bufferView\":4,\"componentType\":5126,\"type\":\"VEC3\",\"count\":3},"
        "{\"bufferView\":5,\"componentType\":5126,\"type\":\"VEC4\",\"count\":3}],"
        "\"images\":[{%s}%s],\"samplers\":[{\"wrapS\":%u,\"magFilter\":9728,\"minFilter\":%u},"
        "{\"wrapS\":33071,\"wrapT\":33071,\"magFilter\":9728,\"minFilter\":9987}],"
        "\"textures\":[{%s,\"sampler\":0},{%s,\"sampler\":1}%s],"
        "\"materials\":[{\"name\":\"Surface\",\"doubleSided\":true,%s"
        "\"pbrMetallicRoughness\":{\"baseColorFactor\":[1,0.5,1,1],\"baseColorTexture\":{\"index\":0,"
        "\"extensions\":{\"KHR_texture_transform\":{\"texCoord\":4,\"scale\":[-1,1],"
        "\"offset\":[1.35,0.5],\"rotation\":1.57079632679}}}%s},"
        "\"emissiveFactor\":[0.5,0.5,0.5],\"emissiveTexture\":{\"index\":1},%s%s}%s],"
        "\"meshes\":[{\"primitives\":[{\"material\":0,\"attributes\":{\"POSITION\":0,"
        "\"TEXCOORD_0\":1,\"TEXCOORD_1\":1,\"TEXCOORD_%u\":2,\"COLOR_0\":3,\"NORMAL\":4%s}%s}]}],"
        "\"nodes\":[{\"mesh\":0,\"scale\":[-1,1,1]}],\"scenes\":[{\"nodes\":[0]}]}",
        basis ? ",\"KHR_texture_basisu\"" : webp ? ",\"EXT_texture_webp\"" : "",
        variants ? ",\"KHR_materials_variants\"" : "",
        emissive ? ",\"KHR_materials_emissive_strength\"" : "",
        basis ? "\"extensionsRequired\":[\"KHR_texture_basisu\"]," :
            webp ? "\"extensionsRequired\":[\"EXT_texture_webp\"]," : (flags & FIXTURE_REQUIRED) != 0 ?
            "\"extensionsRequired\":[\"KHR_texture_transform\",\"KHR_materials_unlit\"]," : "",
        variants ? "\"extensions\":{\"KHR_materials_variants\":{\"variants\":[{\"name\":\"Red\"},{\"name\":\"Default\"}]}}," : "",
        sizeof(vertices) + image_size, image_size,
        external != NULL ? "\"uri\":\"texture.jpg\"" : basis ? "\"bufferView\":6,\"mimeType\":\"image/ktx2\"" :
            webp ? "\"bufferView\":6,\"mimeType\":\"image/webp\"" :
            "\"bufferView\":6,\"mimeType\":\"image/png\"",
        pbr ? ",{\"uri\":\"data:image/png;base64,"
              "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR4nGNouHoPAAQMAjRPO+b/AAAAAElFTkSuQmCC\"}" : "",
        wrap, min_filter, texture_source, texture_source,
        pbr ? ",{\"source\":1}" : "", coverage,
        pbr ? ",\"metallicFactor\":0.7,\"roughnessFactor\":0.8,"
              "\"metallicRoughnessTexture\":{\"index\":1,\"texCoord\":1}" : "",
        pbr ? "\"normalTexture\":{\"index\":2,\"texCoord\":1,\"scale\":0.75},"
              "\"occlusionTexture\":{\"index\":1,\"strength\":0.2}" : "\"extensions\":{\"KHR_materials_unlit\":{}}",
        emissive ? ",\"extensions\":{\"KHR_materials_emissive_strength\":{\"emissiveStrength\":16}}" : "",
        variants ? ",{\"name\":\"Red\",\"doubleSided\":true,\"extensions\":{\"KHR_materials_unlit\":{}},"
            "\"pbrMetallicRoughness\":{\"baseColorFactor\":[1,0,0,1]}}" : "",
        (flags & FIXTURE_MISSING_UV) != 0 ? 3U : 4U, (flags & FIXTURE_TANGENT) != 0 ? ",\"TANGENT\":5" : "",
        variants ? ",\"extensions\":{\"KHR_materials_variants\":{\"mappings\":[{\"material\":1,\"variants\":[0]}]}}" : "");
    assert(written > 0 && (size_t)written < sizeof(json));
    const size_t padded = ((size_t)written + 3) & ~(size_t)3;
    const size_t bin_size = (sizeof(vertices) + image_size + 3) & ~(size_t)3;
    const size_t size = padded + bin_size + 28;
    uint8_t glb[8192] = {0};
    assert(size <= sizeof(glb));
    memcpy(glb, "glTF", 4);
    put_u32(glb + 4, 2);
    put_u32(glb + 8, (uint32_t)size);
    put_u32(glb + 12, (uint32_t)padded);
    memcpy(glb + 16, "JSON", 4);
    memset(glb + 20, ' ', padded);
    memcpy(glb + 20, json, (size_t)written);
    uint8_t *bin = glb + 20 + padded;
    put_u32(bin, (uint32_t)bin_size);
    memcpy(bin + 4, "BIN", 3);
    memcpy(bin + 8, vertices, sizeof(vertices));
    memcpy(bin + 8 + sizeof(vertices), image, image_size);
    const sulfur_gltf_configuration gltf = {.resolve_relative = external != NULL ? resolve_fixture : NULL, .resolve_user = external,
        .max_decoded_image_bytes = (flags & FIXTURE_IMAGE_BUDGET) != 0 ? 104 : 0};
    const sulfur_model_configuration config = {.gltf = &gltf};
    return sulfur_model_load_memory(glb, size, "https://example.invalid/phase3.gltf", &config, diagnostic, model);
}

static void render_textured_models(void)
{
    sulfur_graphics_context *context;
    sulfur_graphics_target *target;
    assert(sulfur_graphics_context_create(&context) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_offscreen_target_create(context, MATERIAL_SIZE, MATERIAL_SIZE, &target) == SULFUR_STATUS_SUCCESS);
    uint8_t pixels[MATERIAL_SIZE * MATERIAL_SIZE * 4], comparison[sizeof(pixels)];
    const size_t center = 4 * (MATERIAL_SIZE * (MATERIAL_SIZE / 2) + MATERIAL_SIZE / 2);
    sulfur_model *model;
    sulfur_model_diagnostic diagnostic;
    struct texture_fixture external = {palette_png, sizeof(palette_png), 0, 0};
    assert(textured_model("", 9728, 33648, FIXTURE_REQUIRED, &external, &model, &diagnostic) == SULFUR_STATUS_SUCCESS);
    assert(external.requests == 1 && external.releases == 1);
    const sulfur_scene_asset *scene = sulfur_model_get_scene(model);
    assert(scene->material_image_count == 1);
    assert(strcmp(scene->material_images[0].path, "https://example.invalid/assets/texture.jpg") == 0);
    assert(scene->materials[0].diffuse_map.texcoord_set == 4 && scene->materials[0].pbr.emissive_map.image == UINT32_MAX);
    sulfur_image_information info;
    const uint8_t *source;
    assert(sulfur_image_get_information(scene->material_images[0].image, &info) == SULFUR_STATUS_SUCCESS);
    assert(info.width == 3 && info.height == 5 && scene->material_images[0].has_transparency);
    assert(sulfur_image_get_pixels(scene->material_images[0].image, &source) == SULFUR_STATUS_SUCCESS);
    assert(source[0] == 128 && source[3] == 64);
    render_material(context, target, model, NULL, pixels);
    assert(pixels[center] == 0 && pixels[center + 1] >= 98 && pixels[center + 1] <= 101 && pixels[center + 2] == 0);

    const sulfur_graphics_light light = {.type = SULFUR_LIGHT_AMBIENT, .color = {1, 1, 1}, .intensity = 10, .enabled = true};
    assert(textured_model("", 9728, 33648, 0, NULL, &model, &diagnostic) == SULFUR_STATUS_SUCCESS);
    render_material(context, target, model, &light, comparison);
    assert(memcmp(pixels, comparison, sizeof(pixels)) == 0);

    assert(textured_model("", 9728, 33648, FIXTURE_WEBP, NULL, &model, &diagnostic) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_model_get_scene(model)->material_image_count == 1);
    render_material(context, target, model, NULL, comparison);
    assert(memcmp(pixels, comparison, sizeof(pixels)) == 0);

    assert(textured_model("", 9987, 33648, FIXTURE_BASIS, NULL, &model, &diagnostic) == SULFUR_STATUS_SUCCESS);
    scene = sulfur_model_get_scene(model);
    assert(scene->material_image_count == 1 && scene->material_images[0].has_transparency);
    assert(sulfur_image_mip_level_count(scene->material_images[0].image) == 2);
    render_material(context, target, model, NULL, comparison);
    assert(comparison[center] > 0 && comparison[center] < comparison[center + 1] &&
        comparison[center + 1] < comparison[center + 2]);
    assert(textured_model("", 9987, 33648, FIXTURE_BASIS | FIXTURE_IMAGE_BUDGET, NULL,
        &model, &diagnostic) == SULFUR_STATUS_SUCCESS);
    uint8_t portable[sizeof(comparison)];
    render_material(context, target, model, NULL, portable);
    for (size_t i = 0; i < sizeof(portable); ++i) {
        assert(abs((int)comparison[i] - portable[i]) <= 10);
    }

    assert(textured_model("", 9728, 33648, FIXTURE_VARIANTS, NULL, &model, &diagnostic) == SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *instance;
    sulfur_graphics_scene_renderer *renderer;
    scene = sulfur_model_get_scene(model);
    assert(scene->material_variant_count == 2);
    assert(sulfur_scene_instance_create(scene, &instance) == SULFUR_STATUS_SUCCESS);
    sulfur_model_destroy(model);
    assert(sulfur_scene_instance_update(instance) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_scene_renderer_create(context, instance, &renderer) == SULFUR_STATUS_SUCCESS);
    render_material_frame(renderer, target, NULL, comparison);
    assert(memcmp(pixels, comparison, sizeof(pixels)) == 0);
    assert(sulfur_scene_instance_set_material_variant(instance, 0) == SULFUR_STATUS_SUCCESS);
    render_material_frame(renderer, target, NULL, comparison);
    assert(comparison[center] > 0 && comparison[center + 1] == 0 && comparison[center + 2] == 0);
    assert(sulfur_scene_instance_set_material_variant(instance, 1) == SULFUR_STATUS_SUCCESS);
    render_material_frame(renderer, target, NULL, comparison);
    assert(memcmp(pixels, comparison, sizeof(pixels)) == 0);
    assert(sulfur_graphics_scene_renderer_destroy(renderer) == SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance_destroy(instance);

    assert(textured_model("\"alphaMode\":\"MASK\",\"alphaCutoff\":1.1,", 9728, 33648, 0, NULL,
        &model, &diagnostic) == SULFUR_STATUS_SUCCESS);
    render_material(context, target, model, NULL, comparison);
    assert(comparison[center + 1] == 0);
    assert(textured_model("\"alphaMode\":\"BLEND\",", 9728, 33648, 0, NULL,
        &model, &diagnostic) == SULFUR_STATUS_SUCCESS);
    render_material(context, target, model, NULL, comparison);
    assert(comparison[center + 1] > 0 && comparison[center + 1] < pixels[center + 1]);
    assert(textured_model("", 9728, 33648, FIXTURE_MISSING_UV, NULL, &model, &diagnostic) == SULFUR_STATUS_INVALID_ARGUMENT);
    assert(strcmp(diagnostic.gltf.property, "primitives.texCoord") == 0);
    assert(textured_model("", 9987, 9999, 0, NULL, &model, &diagnostic) == SULFUR_STATUS_INVALID_ARGUMENT);

    assert(textured_model("", 9987, 10497, FIXTURE_PBR, NULL, &model, &diagnostic) == SULFUR_STATUS_SUCCESS);
    scene = sulfur_model_get_scene(model);
    const sulfur_mesh_material *material = &scene->materials[0];
    assert(material->pbr.metallic == .7f && material->pbr.roughness == .8f);
    assert(material->pbr.metallic_map.channel == SULFUR_TEXTURE_BLUE &&
        material->pbr.roughness_map.channel == SULFUR_TEXTURE_GREEN &&
        material->pbr.occlusion_map.channel == SULFUR_TEXTURE_RED);
    assert(material->pbr.occlusion_map.value_base == .8f && material->pbr.occlusion_map.value_gain == .2f);
    assert(material->pbr.normal_map.texcoord_set == 1 && material->pbr.normal_strength == .75f);
    assert(material->pbr.emissive_map.texture != material->diffuse_map.texture &&
        material->pbr.emissive_map.image == material->diffuse_map.image &&
        material->pbr.metallic_map.texture == material->pbr.emissive_map.texture);
    assert(scene->meshes[0].geometry.tangents != NULL);
    render_material(context, target, model, NULL, comparison);
    assert(comparison[center] >= 91 && comparison[center] <= 94 &&
        comparison[center + 1] == 0 && comparison[center + 2] == 0);

    const sulfur_graphics_light tilted = {.type = SULFUR_LIGHT_DIRECTIONAL, .color = {1, 1, 1},
        .direction = {0, -.7f, -.7f}, .intensity = 2, .enabled = true};
    assert(textured_model("", 9987, 10497, FIXTURE_PBR, NULL, &model, &diagnostic) == SULFUR_STATUS_SUCCESS);
    render_material(context, target, model, &tilted, pixels);
    assert(textured_model("", 9987, 10497, FIXTURE_PBR | FIXTURE_TANGENT, NULL, &model, &diagnostic) ==
        SULFUR_STATUS_SUCCESS);
    assert(sulfur_model_get_scene(model)->meshes[0].geometry.tangents[0].w == -1.f);
    render_material(context, target, model, &tilted, comparison);
    assert(memcmp(pixels, comparison, sizeof(pixels)) != 0);

    const unsigned filters[] = {9728, 9729, 9984, 9985, 9986, 9987};
    for (size_t i = 0; i < sizeof(filters) / sizeof(*filters); ++i) {
        assert(textured_model("", filters[i], 10497, FIXTURE_CHECKER, NULL, &model, &diagnostic) == SULFUR_STATUS_SUCCESS);
        render_material(context, target, model, NULL, comparison);
        if (i == 0) {
            memcpy(pixels, comparison, sizeof(pixels));
        } else if (i >= 2) {
            unsigned sum = 0, variation = 0;
            for (size_t x = 23; x < 41; ++x) {
                const size_t pixel = 4 * (MATERIAL_SIZE * (MATERIAL_SIZE / 2) + x);
                sum += comparison[pixel];
                variation += pixels[pixel] < 4 || pixels[pixel] > 133;
                assert(comparison[pixel] > 27 && comparison[pixel] < 130);
            }
            assert(variation > 12 && sum > 1000 && sum < 2150);
        }
    }
    sulfur_graphics_target_destroy(target);
    assert(sulfur_graphics_context_destroy(context) == SULFUR_STATUS_SUCCESS);
}

static void render_emissive_strength(void)
{
    sulfur_graphics_context *context;
    sulfur_graphics_target *target;
    assert(sulfur_graphics_context_create(&context) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_offscreen_target_create_hdr(context, MATERIAL_SIZE, MATERIAL_SIZE, &target) == SULFUR_STATUS_SUCCESS);
    float pixels[MATERIAL_SIZE * MATERIAL_SIZE * 4];
    const size_t center = 4 * (MATERIAL_SIZE * (MATERIAL_SIZE / 2) + MATERIAL_SIZE / 2);
    float baseline = 0.f;
    for (unsigned i = 0; i < 2; ++i) {
        sulfur_model *model;
        sulfur_model_diagnostic diagnostic;
        assert(textured_model("", 9728, 10497, FIXTURE_PBR | (i == 0 ? 0 : FIXTURE_EMISSIVE), NULL,
            &model, &diagnostic) == SULFUR_STATUS_SUCCESS);
        sulfur_scene_instance *instance;
        sulfur_graphics_scene_renderer *renderer;
        assert(sulfur_scene_instance_create(sulfur_model_get_scene(model), &instance) == SULFUR_STATUS_SUCCESS);
        sulfur_model_destroy(model);
        assert(sulfur_scene_instance_update(instance) == SULFUR_STATUS_SUCCESS);
        assert(sulfur_graphics_scene_renderer_create(context, instance, &renderer) == SULFUR_STATUS_SUCCESS);
        draw_material_frame(renderer, target, NULL);
        assert(sulfur_graphics_target_read_rgba32f(target, pixels, sizeof(pixels) / sizeof(*pixels)) == SULFUR_STATUS_SUCCESS);
        if (i == 0) {
            baseline = pixels[center];
            assert(baseline > .1f && baseline < .12f);
        } else {
            assert(pixels[center] > 1.f && fabsf(pixels[center] - 16.f * baseline) < .0001f);
        }
        assert(pixels[center + 1] == 0.f && pixels[center + 2] == 0.f && pixels[center + 3] == 1.f);
        assert(sulfur_graphics_scene_renderer_destroy(renderer) == SULFUR_STATUS_SUCCESS);
        sulfur_scene_instance_destroy(instance);
    }
    sulfur_graphics_target_destroy(target);
    assert(sulfur_graphics_context_destroy(context) == SULFUR_STATUS_SUCCESS);
}

static void render_index_of_refraction(void)
{
    const char format[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"extensionsUsed\":[\"KHR_materials_ior\"],\"extensionsRequired\":[\"KHR_materials_ior\"],"
        "\"buffers\":[{\"byteLength\":36,\"uri\":\"data:application/octet-stream;base64,"
        "AACAvwAAgL8AAAAAAAAAQAAAgL8AAAAAAAAAvwAAAEAAAAAA\"}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteLength\":36}],"
        "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\","
        "\"min\":[-1,-1,0],\"max\":[2,2,0]}],"
        "\"materials\":[{\"doubleSided\":true,\"pbrMetallicRoughness\":{"
        "\"baseColorFactor\":[0.4,0.4,0.4,1],\"metallicFactor\":0.5,\"roughnessFactor\":1},"
        "\"extensions\":{\"KHR_materials_ior\":{\"ior\":%s}}}],"
        "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},\"material\":0}]}],"
        "\"nodes\":[{\"mesh\":0}],\"scenes\":[{\"nodes\":[0]}]}";
    const char *ior[] = {"1", "1.5", "2.42", "0"};
    const float reflectance[] = {0.f, .04f, .17239492f, 1.f};
    const sulfur_graphics_light ambient = {.type = SULFUR_LIGHT_AMBIENT, .color = {1,1,1},
        .intensity = 1.f, .enabled = true};
    const sulfur_graphics_light directional = {.type = SULFUR_LIGHT_DIRECTIONAL, .color = {1,1,1},
        .direction = {0,0,-1}, .intensity = 1.f, .enabled = true};
    sulfur_graphics_context *context;
    sulfur_graphics_target *target;
    assert(sulfur_graphics_context_create(&context) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_offscreen_target_create_hdr(context, MATERIAL_SIZE, MATERIAL_SIZE, &target) == SULFUR_STATUS_SUCCESS);
    float pixels[MATERIAL_SIZE * MATERIAL_SIZE * 4];
    const size_t center = 4 * (MATERIAL_SIZE * (MATERIAL_SIZE / 2) + MATERIAL_SIZE / 2);
    for (size_t i = 0; i < sizeof(ior) / sizeof(*ior); ++i) {
        uint8_t glb[20 + sizeof(format) + 16] = {0};
        const int length = snprintf((char *)glb + 20, sizeof(glb) - 20, format, ior[i]);
        assert(length > 0 && (size_t)length < sizeof(glb) - 20);
        const uint32_t padded = ((uint32_t)length + 3U) & ~3U;
        memcpy(glb, "glTF", 4);
        put_u32(glb + 4, 2);
        put_u32(glb + 8, 20U + padded);
        put_u32(glb + 12, padded);
        memcpy(glb + 16, "JSON", 4);
        memset(glb + 20 + length, ' ', padded - (uint32_t)length);
        sulfur_model *model;
        assert(sulfur_model_load_memory(glb, 20U + padded, NULL, NULL, NULL, &model) == SULFUR_STATUS_SUCCESS);
        sulfur_scene_instance *instance;
        sulfur_graphics_scene_renderer *renderer;
        assert(sulfur_scene_instance_create(sulfur_model_get_scene(model), &instance) == SULFUR_STATUS_SUCCESS);
        sulfur_model_destroy(model);
        assert(sulfur_scene_instance_update(instance) == SULFUR_STATUS_SUCCESS);
        assert(sulfur_graphics_scene_renderer_create(context, instance, &renderer) == SULFUR_STATUS_SUCCESS);
        const float diffuse = .2f * (1.f - reflectance[i]);
        draw_material_frame(renderer, target, &ambient);
        assert(sulfur_graphics_target_read_rgba32f(target, pixels, sizeof(pixels) / sizeof(*pixels)) == SULFUR_STATUS_SUCCESS);
        assert(fabsf(pixels[center] - diffuse) < .0001f);
        draw_material_frame(renderer, target, &directional);
        assert(sulfur_graphics_target_read_rgba32f(target, pixels, sizeof(pixels) / sizeof(*pixels)) == SULFUR_STATUS_SUCCESS);
        const float reflection = .5f * (reflectance[i] + .4f);
        assert(fabsf(pixels[center] - (diffuse + .25f * reflection) / 3.14159265f) < .0001f);
        assert(sulfur_graphics_scene_renderer_destroy(renderer) == SULFUR_STATUS_SUCCESS);
        sulfur_scene_instance_destroy(instance);
    }
    sulfur_graphics_target_destroy(target);
    assert(sulfur_graphics_context_destroy(context) == SULFUR_STATUS_SUCCESS);
}

static sulfur_vec3f render_layer_material(sulfur_graphics_context *context, sulfur_graphics_target *target,
    const sulfur_graphics_light *light, sulfur_graphics_environment *environment, const char *extensions)
{
    const char format[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"extensionsUsed\":[\"KHR_materials_specular\",\"KHR_materials_clearcoat\",\"KHR_materials_sheen\","
        "\"KHR_materials_anisotropy\",\"KHR_texture_transform\"],"
        "\"buffers\":[{\"byteLength\":144,\"uri\":\"data:application/octet-stream;base64,"
        "AACAvwAAgL8AAAAAAAAAQAAAgL8AAAAAAACAvwAAAEAAAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/"
        "AACAPwAAAAAAAAAAAACAPwAAgD8AAAAAAAAAAAAAgD8AAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/\"}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteLength\":36},{\"buffer\":0,\"byteOffset\":36,\"byteLength\":36},"
        "{\"buffer\":0,\"byteOffset\":72,\"byteLength\":48},{\"buffer\":0,\"byteOffset\":120,\"byteLength\":24}],"
        "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\","
        "\"min\":[-1,-1,0],\"max\":[2,2,0]},{\"bufferView\":1,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
        "{\"bufferView\":2,\"componentType\":5126,\"count\":3,\"type\":\"VEC4\"},"
        "{\"bufferView\":3,\"componentType\":5126,\"count\":3,\"type\":\"VEC2\"}],"
        "\"images\":[{\"uri\":\"data:image/png;base64,"
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGNocPjvAAAFAwIA7risDgAAAABJRU5ErkJggg==\"},"
        "{\"uri\":\"data:image/png;base64,"
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP43/D/PwAIfgN+VfwVfQAAAABJRU5ErkJggg==\"},"
        "{\"uri\":\"data:image/png;base64,"
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP42nDuPwAH9ANDYVCAgwAAAABJRU5ErkJggg==\"}],"
        "\"textures\":[{\"source\":0},{\"source\":1},{\"source\":2}],"
        "\"materials\":[{\"pbrMetallicRoughness\":{"
        "\"baseColorFactor\":[0,0,0,1],\"metallicFactor\":0,\"roughnessFactor\":0.5},\"extensions\":{%s}}],"
        "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"NORMAL\":1,\"TANGENT\":2,"
        "\"TEXCOORD_0\":3,\"TEXCOORD_1\":3},\"material\":0}]}],"
        "\"nodes\":[{\"mesh\":0}],\"scenes\":[{\"nodes\":[0]}]}";
    uint8_t glb[20 + sizeof(format) + 512] = {0};
    const int length = snprintf((char *)glb + 20, sizeof(glb) - 20, format, extensions);
    assert(length > 0 && (size_t)length < sizeof(glb) - 20);
    const uint32_t padded = ((uint32_t)length + 3U) & ~3U;
    memcpy(glb, "glTF", 4);
    put_u32(glb + 4, 2);
    put_u32(glb + 8, 20U + padded);
    put_u32(glb + 12, padded);
    memcpy(glb + 16, "JSON", 4);
    memset(glb + 20 + length, ' ', padded - (uint32_t)length);
    sulfur_model *model;
    assert(sulfur_model_load_memory(glb, 20U + padded, NULL, NULL, NULL, &model) == SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance *instance;
    sulfur_graphics_scene_renderer *renderer;
    assert(sulfur_scene_instance_create(sulfur_model_get_scene(model), &instance) == SULFUR_STATUS_SUCCESS);
    sulfur_model_destroy(model);
    if (environment != NULL) {
        static const sulfur_environment_source placeholder = {.type = SULFUR_ENVIRONMENT_PREPARED};
        const sulfur_scene_environment lighting = {.source = &placeholder,
            .settings = sulfur_environment_default_settings(), .enabled = true};
        assert(sulfur_scene_instance_set_environment(instance, &lighting) == SULFUR_STATUS_SUCCESS);
    }
    assert(sulfur_scene_instance_update(instance) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_scene_renderer_create(context, instance, &renderer) == SULFUR_STATUS_SUCCESS);
    draw_material_frame_with_environment(renderer, target, light, environment);
    float pixels[MATERIAL_SIZE * MATERIAL_SIZE * 4];
    assert(sulfur_graphics_target_read_rgba32f(target, pixels, sizeof(pixels) / sizeof(*pixels)) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_scene_renderer_destroy(renderer) == SULFUR_STATUS_SUCCESS);
    sulfur_scene_instance_destroy(instance);
    const size_t center = 4 * (MATERIAL_SIZE * (MATERIAL_SIZE / 2) + MATERIAL_SIZE / 2);
    assert(pixels[center + 3] == 1.f);
    return (sulfur_vec3f){pixels[center], pixels[center + 1], pixels[center + 2]};
}

static void render_pbr_layers(void)
{
    sulfur_graphics_context *context;
    sulfur_graphics_target *target;
    assert(sulfur_graphics_context_create(&context) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_offscreen_target_create_hdr(context, MATERIAL_SIZE, MATERIAL_SIZE, &target) == SULFUR_STATUS_SUCCESS);
    const sulfur_graphics_light front = {.type = SULFUR_LIGHT_DIRECTIONAL, .color = {1, 1, 1},
        .direction = {0, 0, -1}, .intensity = 1.f, .enabled = true};
    sulfur_graphics_light side = front;
    side.direction = (sulfur_vec3f){-.6f, 0, -.8f};
    const sulfur_vec3f black = render_layer_material(context, target, &front, NULL,
        "\"KHR_materials_specular\":{\"specularFactor\":0}");
    assert(black.x == 0.f && black.y == 0.f && black.z == 0.f);
    const sulfur_vec3f specular = render_layer_material(context, target, &front, NULL,
        "\"KHR_materials_specular\":{\"specularColorFactor\":[2,0,1],\"specularTexture\":{\"index\":0},"
        "\"specularColorTexture\":{\"index\":0,\"extensions\":{\"KHR_texture_transform\":{\"texCoord\":1}}}}");
    const sulfur_pbr_optics defaults = sulfur_pbr_optics_default();
    assert(defaults.transmission == 0.f && defaults.iridescence_thickness_max_nm == 400.f);
    const sulfur_vec3f thin_film = render_layer_material(context, target, &front, NULL,
        "\"KHR_materials_iridescence\":{\"iridescenceFactor\":1,\"iridescenceThicknessMinimum\":325,"
        "\"iridescenceThicknessMaximum\":325,\"iridescenceTexture\":{\"index\":0}}");
    assert(fabsf(thin_film.x - thin_film.y) > .001f);

    const float pi = 3.141592654f;
    const float specular_blue = .04f * (64.f / 255.f) / (.25f * pi);
    assert(fabsf(specular.z - specular_blue) < .0001f);
    assert(fabsf(specular.x - specular_blue * (2.f * .2158605f)) < .0001f && specular.y == 0.f);

    const sulfur_vec3f coat = render_layer_material(context, target, &front, NULL,
        "\"KHR_materials_specular\":{\"specularFactor\":0},\"KHR_materials_clearcoat\":{"
        "\"clearcoatFactor\":1,\"clearcoatRoughnessFactor\":0.8,\"clearcoatTexture\":{\"index\":0},"
        "\"clearcoatRoughnessTexture\":{\"index\":0}}");
    const float coat_roughness = .8f * (64.f / 255.f);
    const float coat_alpha = coat_roughness * coat_roughness;
    const float coat_red = .04f * (128.f / 255.f) / (4.f * pi * coat_alpha * coat_alpha);
    assert(fabsf(coat.x - coat_red) < .0003f && coat.x == coat.y && coat.y == coat.z);
    const sulfur_vec3f coat_tilted = render_layer_material(context, target, &front, NULL,
        "\"KHR_materials_specular\":{\"specularFactor\":0},\"KHR_materials_clearcoat\":{"
        "\"clearcoatFactor\":1,\"clearcoatRoughnessFactor\":0.8,\"clearcoatTexture\":{\"index\":0},"
        "\"clearcoatRoughnessTexture\":{\"index\":0},\"clearcoatNormalTexture\":{\"index\":2}}");
    assert(coat_tilted.x > 0.f && coat_tilted.x < coat.x * .05f);

    const sulfur_vec3f sheen = render_layer_material(context, target, &side, NULL,
        "\"KHR_materials_specular\":{\"specularFactor\":0},\"KHR_materials_sheen\":{"
        "\"sheenColorFactor\":[1,0,0],\"sheenRoughnessFactor\":0.9}");
    const sulfur_vec3f sheen_textured = render_layer_material(context, target, &side, NULL,
        "\"KHR_materials_specular\":{\"specularFactor\":0},\"KHR_materials_sheen\":{"
        "\"sheenColorFactor\":[1,0,0],\"sheenRoughnessFactor\":0.9,"
        "\"sheenColorTexture\":{\"index\":0},\"sheenRoughnessTexture\":{\"index\":1}}");
    assert(sheen.x > .005f && sheen.y == 0.f && sheen.z == 0.f);
    assert(fabsf(sheen_textured.x - sheen.x * .2158605f) < .0001f);

    const sulfur_vec3f tangent = render_layer_material(context, target, &side, NULL,
        "\"KHR_materials_anisotropy\":{\"anisotropyStrength\":1,\"anisotropyTexture\":{\"index\":1}}");
    const sulfur_vec3f rotated = render_layer_material(context, target, &side, NULL,
        "\"KHR_materials_anisotropy\":{\"anisotropyStrength\":1,\"anisotropyRotation\":1.5707963,"
        "\"anisotropyTexture\":{\"index\":1}}");
    assert(rotated.x > 0.f && tangent.x > 3.f * rotated.x);

    sulfur_graphics_environment *environment;
    const sulfur_graphics_environment_source source = {.type = SULFUR_GRAPHICS_ENVIRONMENT_UNIFORM, .color = {1, 1, 1}};
    const sulfur_graphics_environment_quality quality = {.face_size = 4, .diffuse_size = 2,
        .diffuse_samples = 16, .specular_samples = 16};
    assert(sulfur_graphics_environment_create(context, &source, &quality, &environment) == SULFUR_STATUS_SUCCESS);
    const sulfur_vec3f layered = render_layer_material(context, target, NULL, environment,
        "\"KHR_materials_specular\":{\"specularFactor\":0},\"KHR_materials_sheen\":{"
        "\"sheenColorFactor\":[1,0,0],\"sheenRoughnessFactor\":1,\"sheenColorTexture\":{\"index\":0}},"
        "\"KHR_materials_clearcoat\":{\"clearcoatFactor\":0.5,\"clearcoatRoughnessFactor\":0.5}");
    assert(layered.x > layered.y && layered.y > 0.f && layered.y == layered.z);
    sulfur_graphics_target_destroy(target);
    assert(sulfur_graphics_environment_destroy(environment) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_context_destroy(context) == SULFUR_STATUS_SUCCESS);
}

static void load_zstandard_cubemap(void)
{
    const uint8_t ktx[215] = {
        0xab,'K','T','X',' ','2','0',0xbb,13,10,26,10,
        [12] = 37, [16] = 1, [20] = 1, [24] = 1, [36] = 6, [40] = 1, [44] = 2,
        [48] = 104, [52] = 92, [80] = 196, [88] = 19, [96] = 24,
        [104] = 92, [112] = 2, [114] = 88, [116] = 1, 1, 1, [124] = 4,
        [134] = 7, [144] = 255, [148] = 8, [150] = 7, 1, [160] = 255,
        [164] = 16, [166] = 7, 2, [176] = 255, [180] = 24, [182] = 7, 31, [192] = 255,
        [196] = 0x28,0xb5,0x2f,0xfd,0x20,0x18,0x55,0,0,0x20,0x32,0x3c,0x46,0xff,1,0,0xd3,0x8e,0x08,
    };
    sulfur_image *image;
    assert(sulfur_image_decode_memory(ktx, sizeof(ktx), 0, 0, &image) == SULFUR_STATUS_SUCCESS);
    sulfur_image_layout layout;
    assert(sulfur_image_get_layout(image, &layout) == SULFUR_STATUS_SUCCESS && layout.faces == 6);
    sulfur_image_information info;
    const void *bytes;
    assert(sulfur_image_get_mip_level(image, 0, &info, &bytes) == SULFUR_STATUS_SUCCESS && info.byte_count == 24);
    assert(memcmp((const uint8_t *)bytes + 20, (const uint8_t[]){50,60,70,255}, 4) == 0);
    sulfur_graphics_context *context;
    sulfur_graphics_target *target;
    sulfur_graphics_texture *texture;
    assert(sulfur_graphics_context_create(&context) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_offscreen_target_create(context, 4, 4, &target) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_graphics_texture_create_from_image(context, image, &texture) == SULFUR_STATUS_SUCCESS);
    VkImageViewType type;
    VkDescriptorImageInfo descriptor;
    assert(sulfur_graphics_texture_get_native(texture, &type, &descriptor) == SULFUR_STATUS_SUCCESS);
    assert(type == VK_IMAGE_VIEW_TYPE_CUBE && descriptor.imageView != VK_NULL_HANDLE);
    assert(sulfur_graphics_texture_destroy(texture) == SULFUR_STATUS_SUCCESS);
    sulfur_graphics_target_destroy(target);
    assert(sulfur_graphics_context_destroy(context) == SULFUR_STATUS_SUCCESS);
    sulfur_image_destroy(image);
}

int main(void)
{
    load_zstandard_cubemap();
    render_common_model();
    render_instanced_gltf();
    render_animated_glb();
    render_textured_models();
    render_emissive_strength();
    render_index_of_refraction();
    render_pbr_layers();
    const char external[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"buffers\":[{\"byteLength\":4,\"uri\":\"values.bin\"}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteLength\":4}],"
        "\"accessors\":[{\"bufferView\":0,\"count\":1,\"componentType\":5125,\"type\":\"SCALAR\"}]}";
    sulfur_gltf_configuration config;
    sulfur_gltf_configuration_default(&config);
    config.resolve_relative = resolve;
    if (!inspect(external, strlen(external), &config, SULFUR_GLTF_JSON, UINT32_C(0xf2345678))) {
        return 1;
    }
    const char json[] = "{\"asset\":{\"version\":\"2.0\"},\"buffers\":[{\"byteLength\":4}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteLength\":4}],"
        "\"accessors\":[{\"bufferView\":0,\"count\":1,\"componentType\":5125,\"type\":\"SCALAR\"}]}";
    uint8_t glb[256] = {0};
    const size_t padded = (strlen(json) + 3) & ~(size_t)3;
    memcpy(glb, "glTF", 4);
    put_u32(glb + 4, 2);
    put_u32(glb + 8, (uint32_t)padded + 32);
    put_u32(glb + 12, (uint32_t)padded);
    memcpy(glb + 16, "JSON", 4);
    memset(glb + 20, ' ', padded);
    memcpy(glb + 20, json, strlen(json));
    uint8_t *bin = glb + 20 + padded;
    put_u32(bin, 4);
    memcpy(bin + 4, "BIN", 3);
    put_u32(bin + 8, UINT32_C(0xfedcba98));
    return inspect(glb, padded + 32, NULL, SULFUR_GLTF_GLB, UINT32_C(0xfedcba98)) && build_mesh() ? 0 : 1;
}
