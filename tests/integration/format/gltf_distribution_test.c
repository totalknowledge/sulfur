#undef NDEBUG

#include <sulfur/format/gltf.h>
#include <sulfur/format/model.h>
#include <sulfur/graphics_scene.h>
#include <sulfur/format/mesh.h>

#include <assert.h>
#include <stdio.h>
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

static bool inspect(const void *source, size_t bytes, const sulfur_gltf_config *config, sulfur_gltf_format format,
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
    sulfur_gltf_buffer_info buffer;
    uint32_t value;
    const sulfur_gltf_info *info = sulfur_gltf_get_info(document);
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
        "\"buffers\":[{\"byteLength\":81,\"uri\":\"data:application/octet-stream;base64,"
        "AACAvq5HYb4AAAAAAACAPq5HYb4AAAAAAAAAAK5HYT4AAAAAmpmZvuF6lD4AAAAAmpmZPuF6lD4AAAAAAAAAAJqZmb4AAAAAAAECAAMEAAAF\"}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteLength\":72},{\"buffer\":0,\"byteOffset\":72,\"byteLength\":9}],"
        "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":6,\"type\":\"VEC3\","
        "\"min\":[-0.3,-0.3,0],\"max\":[0.3,0.29,0]},"
        "{\"bufferView\":1,\"componentType\":5121,\"count\":3,\"type\":\"SCALAR\"},"
        "{\"bufferView\":1,\"byteOffset\":4,\"componentType\":5121,\"count\":2,\"type\":\"SCALAR\"},"
        "{\"bufferView\":1,\"byteOffset\":8,\"componentType\":5121,\"count\":1,\"type\":\"SCALAR\"}],"
        "\"meshes\":[{\"primitives\":[{\"indices\":1,\"attributes\":{\"POSITION\":0}},"
        "{\"indices\":2,\"mode\":1,\"attributes\":{\"POSITION\":0}},"
        "{\"indices\":3,\"mode\":0,\"attributes\":{\"POSITION\":0}}]}],"
        "\"nodes\":[{\"translation\":[-0.45,0,0],\"children\":[1]},"
        "{\"mesh\":0},{\"mesh\":0,\"translation\":[0.45,0,0],\"scale\":[-1,1,1]}],"
        "\"scenes\":[{\"nodes\":[0,2]}]}";
    sulfur_model *model;
    sulfur_model_diagnostic diagnostic;
    const sulfur_status status = sulfur_model_load_memory(json,sizeof(json)-1,NULL,NULL,&diagnostic,&model);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr,"glTF render fixture: %s\n",diagnostic.gltf.asset.reason);
    }
    assert(status == SULFUR_STATUS_SUCCESS);
    const sulfur_scene_asset *scene = sulfur_model_get_scene(model);
    assert(scene->mesh_count == 1 && scene->node_count == 3 && scene->meshes[0].geometry.section_count == 3);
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
    const sulfur_graphics_light light = {.type = SULFUR_LIGHT_AMBIENT, .enabled = true, .color = {1,1,1}, .intensity = 1};
    sulfur_graphics_scene_draw draw = {.camera.view = sulfur_transform_translation_f32((sulfur_vec3f){0,0,-2}),
        .depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK},
        .additional_lights = &light, .additional_light_count = 1};
    assert(sulfur_transform_orthographic_f32(-1,1,-1,1,.1f,10,&draw.camera.projection) == SULFUR_STATUS_SUCCESS);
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

int main(void)
{
    render_common_model();
    const char external[] = "{\"asset\":{\"version\":\"2.0\"},"
        "\"buffers\":[{\"byteLength\":4,\"uri\":\"values.bin\"}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteLength\":4}],"
        "\"accessors\":[{\"bufferView\":0,\"count\":1,\"componentType\":5125,\"type\":\"SCALAR\"}]}";
    sulfur_gltf_config config;
    sulfur_gltf_config_default(&config);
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
