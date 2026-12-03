#ifndef SULFUR_GLTF_DISPATCH_H
#define SULFUR_GLTF_DISPATCH_H

#include <stddef.h>
#include <sulfur/format/gltf.h>

sulfur_status gltf_build_model_scene(const sulfur_gltf_document *document, size_t selection,
    sulfur_gltf_diagnostic *diagnostic, sulfur_scene **out, const sulfur_gltf_scene_sources **sources);
sulfur_status gltf_identify_json(const void *data, size_t size);

#endif
