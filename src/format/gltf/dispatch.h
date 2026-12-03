#ifndef SULFUR_GLTF_DISPATCH_H
#define SULFUR_GLTF_DISPATCH_H

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int gltf_draco_open(const void *data, size_t size, size_t vertices, size_t *triangles, void **result);
void gltf_draco_close(void *mesh);
bool gltf_draco_attribute(const void *mesh, uint32_t id, unsigned type, size_t components, void *output,
    bool (*cancelled)(void *), void *user);
bool gltf_draco_indices(const void *mesh, size_t width, void *output, bool (*cancelled)(void *), void *user);

#ifdef __cplusplus
}
#endif

#ifdef SULFUR_DRACO_ADAPTER

#include <draco/compression/decode.h>
#include <draco/compression/point_cloud/point_cloud_decoder.h>
#include <draco/core/varint_decoding.h>
#include <draco/metadata/metadata_decoder.h>
#include <climits>
#include <cstring>
#include <new>

int gltf_draco_open(const void *data, size_t size, size_t vertices, size_t *triangles, void **result)
{
    *result = nullptr;
    try {
        draco::DecoderBuffer input;
        input.Init(static_cast<const char *>(data), size);
        draco::DecoderBuffer header_input = input;
        draco::DracoHeader header;
        if (!draco::PointCloudDecoder::DecodeHeader(&header_input, &header).ok() ||
            header.encoder_type != draco::TRIANGULAR_MESH || header.version_major != 2 || header.version_minor != 2) {
            return 1;
        }
        header_input.set_bitstream_version(DRACO_BITSTREAM_VERSION(2, 2));
        if ((header.flags & METADATA_FLAG_MASK) != 0) {
            draco::GeometryMetadata metadata;
            draco::MetadataDecoder reader;
            if (!reader.DecodeGeometryMetadata(&header_input, &metadata)) {
                return 1;
            }
        }
        const bool edge_breaker = header.encoder_method == draco::MESH_EDGEBREAKER_ENCODING;
        uint8_t traversal;
        uint32_t first, second;
        if ((edge_breaker && !header_input.Decode(&traversal)) ||
            !draco::DecodeVarint(&first, &header_input) || !draco::DecodeVarint(&second, &header_input)) {
            return 1;
        }
        const uint32_t face_count = edge_breaker ? second : first, vertex_count = edge_breaker ? first : second;
        if (vertex_count > vertices || face_count > *triangles || face_count == 0) {
            return 1;
        }
        draco::Decoder decoder;
        auto decoded = decoder.DecodeMeshFromBuffer(&input);
        if (!decoded.ok() || decoded.value()->num_points() != vertices ||
            decoded.value()->num_faces() != face_count) {
            return 1;
        }
        *result = std::move(decoded).value().release();
        *triangles = face_count;
        return 0;
    } catch (const std::bad_alloc &) {
        return 2;
    } catch (...) {
        return 1;
    }
}

void gltf_draco_close(void *mesh)
{
    delete static_cast<draco::Mesh *>(mesh);
}

bool gltf_draco_attribute(const void *mesh, uint32_t id, unsigned type, size_t components, void *output,
    bool (*cancelled)(void *), void *user)
{
    const auto *geometry = static_cast<const draco::Mesh *>(mesh);
    const auto *attribute = geometry->GetAttributeByUniqueId(id);
    const draco::DataType kind = type == 5120 ? draco::DT_INT8 : type == 5121 ? draco::DT_UINT8 :
        type == 5122 ? draco::DT_INT16 : type == 5123 ? draco::DT_UINT16 :
        type == 5125 ? draco::DT_UINT32 : type == 5126 ? draco::DT_FLOAT32 : draco::DT_INVALID;
    if (attribute == nullptr || attribute->data_type() != kind || attribute->num_components() != components) {
        return false;
    }
    const size_t stride = components * draco::DataTypeLength(kind);
    auto *bytes = static_cast<unsigned char *>(output);
    for (draco::PointIndex point(0); point < geometry->num_points(); ++point) {
        if (point.value() % 4096 == 0 && cancelled(user)) {
            return false;
        }
        const auto index = attribute->mapped_index(point);
        if (index.value() >= attribute->size()) {
            return false;
        }
        std::memcpy(bytes + point.value() * stride, attribute->GetAddress(index), stride);
    }
    return true;
}

bool gltf_draco_indices(const void *mesh, size_t width, void *output, bool (*cancelled)(void *), void *user)
{
    const auto *geometry = static_cast<const draco::Mesh *>(mesh);
    auto *bytes = static_cast<unsigned char *>(output);
    for (draco::FaceIndex face(0); face < geometry->num_faces(); ++face) {
        if (face.value() % 4096 == 0 && cancelled(user)) {
            return false;
        }
        for (const auto index : geometry->face(face)) {
            const uint32_t value = index.value();
            if (value >= geometry->num_points() || (width == 1 && value >= UINT8_MAX) ||
                (width == 2 && value >= UINT16_MAX)) {
                return false;
            }
            for (size_t byte = 0; byte < width; ++byte) {
                *bytes++ = static_cast<unsigned char>(value >> (byte * CHAR_BIT));
            }
        }
    }
    return true;
}

#else
#include <sulfur/format/gltf.h>

sulfur_status gltf_build_model_scene(const sulfur_gltf_document *document, size_t selection,
    sulfur_gltf_diagnostic *diagnostic, sulfur_scene **out, const sulfur_gltf_scene_sources **sources);
sulfur_status gltf_identify_json(const void *data, size_t size);

#endif
#endif
