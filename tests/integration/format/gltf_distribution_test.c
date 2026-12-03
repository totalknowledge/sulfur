#include <sulfur/format/gltf.h>
#include <sulfur/format/mesh.h>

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

int main(void)
{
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
