#ifndef SULFUR_FORMAT_OBJ_H
#define SULFUR_FORMAT_OBJ_H

#include <sulfur/format/asset.h>
#include <sulfur/format/image.h>
#include <sulfur/mesh.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_obj sulfur_obj;

typedef struct sulfur_obj_diagnostic {
    char file[512];
    size_t line;
    char reason[192];
} sulfur_obj_diagnostic;

typedef struct sulfur_obj_resource {
    const void *data;
    size_t size;
    void (*release)(const void *data, void *user);
    void *user;
} sulfur_obj_resource;

/* The path is normalized and relative to the asset root. On success the bytes
 * remain valid until release, or until load returns when release is NULL. */
typedef sulfur_status (*sulfur_obj_resolve_fn)(const char *path, size_t max_bytes,
    void *user, sulfur_obj_resource *resource);

typedef struct sulfur_obj_profile {
    uint64_t read_ns;
    uint64_t parse_ns;
    uint64_t triangulate_ns;
    uint64_t deduplicate_ns;
    uint64_t normals_ns;
    uint64_t decode_ns;
    size_t peak_bytes;
    size_t retained_bytes;
} sulfur_obj_profile;

typedef struct sulfur_obj_config {
    size_t max_source_bytes;
    size_t max_external_bytes;
    size_t max_line_bytes;
    size_t max_retained_bytes;
    size_t max_decoded_bytes;
    uint64_t max_polygon_work;
    uint32_t max_positions;
    uint32_t max_normals;
    uint32_t max_texcoords;
    uint32_t max_faces;
    uint32_t max_face_vertices;
    uint32_t max_vertices;
    uint32_t max_indices;
    uint32_t max_materials;
    uint32_t max_references;
    uint32_t max_image_dimension;
    bool load_materials;
    bool load_textures;
    bool allow_nonplanar_polygons;
    const char *asset_root;
    sulfur_obj_resolve_fn resolve;
    void *resolve_user;
    sulfur_obj_profile *profile;
    sulfur_asset_resolve_relative_fn resolve_relative;
} sulfur_obj_config;

void sulfur_obj_config_default(sulfur_obj_config *config);
sulfur_status sulfur_obj_load_file(const char *path, const sulfur_obj_config *config,
    sulfur_obj_diagnostic *diagnostic, sulfur_obj **obj);
sulfur_status sulfur_obj_load_memory(const void *data, size_t size, const char *source_name,
    const sulfur_obj_config *config, sulfur_obj_diagnostic *diagnostic, sulfur_obj **obj);
sulfur_status sulfur_obj_load_string(const char *text, const char *source_name,
    const sulfur_obj_config *config, sulfur_obj_diagnostic *diagnostic, sulfur_obj **obj);
sulfur_status sulfur_mtl_load_file(const char *path, const sulfur_obj_config *config,
    sulfur_obj_diagnostic *diagnostic, sulfur_obj **library);
sulfur_status sulfur_mtl_load_memory(const void *data, size_t size, const char *source_name,
    const sulfur_obj_config *config, sulfur_obj_diagnostic *diagnostic, sulfur_obj **library);
/* The asset and all of its members remain borrowed until sulfur_obj_destroy. */
const sulfur_mesh_asset *sulfur_obj_get_mesh(const sulfur_obj *obj);
/* Returns distinct mtllib references in source order. Paths are root-relative
 * when resolved and otherwise use their original spelling. */
const char *const *sulfur_obj_get_material_libraries(const sulfur_obj *obj, uint32_t *count);
void sulfur_obj_destroy(sulfur_obj *obj);

#ifdef __cplusplus
}
#endif

#endif
