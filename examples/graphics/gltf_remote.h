#ifndef SULFUR_EXAMPLE_GLTF_REMOTE_H
#define SULFUR_EXAMPLE_GLTF_REMOTE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sulfur/format/scene_document.h>
#include <sulfur/network.h>

#define GLTF_SAMPLE_ASSETS_BASE_URL \
    "https://raw.githubusercontent.com/KhronosGroup/glTF-Sample-Assets/main/Models/"
#define GLTF_SAMPLE_ASSETS_INDEX_URL \
    GLTF_SAMPLE_ASSETS_BASE_URL "model-index.json"

typedef struct gltf_catalog_variant {
    char *kind;
    char *filename;
} gltf_catalog_variant;

typedef struct gltf_catalog_entry {
    char *name;
    char *label;
    char *tags;
    gltf_catalog_variant *variants;
    size_t variant_count;
} gltf_catalog_entry;

typedef struct gltf_catalog {
    char *base_url;
    gltf_catalog_entry *entries;
    size_t count;
    bool from_remote_index;
} gltf_catalog;

typedef struct gltf_metadata {
    bool parsed;
    bool is_glb;
    char version[32];
    char min_version[32];
    char generator[160];
    char copyright[160];
    size_t default_scene;
    char **scene_names;
    size_t scene_count;
    char **extensions_used;
    size_t extensions_used_count;
    char **extensions_required;
    size_t extensions_required_count;
    size_t supported_used_count;
    size_t unsupported_used_count;
    size_t unsupported_required_count;
    size_t buffer_count;
    size_t buffer_view_count;
    size_t accessor_count;
    size_t texture_count;
    size_t image_count;
    size_t sampler_count;
    size_t material_count;
    size_t mesh_count;
    size_t node_count;
    size_t camera_count;
    size_t skin_count;
    size_t animation_count;
    size_t variant_count;
    uint64_t declared_buffer_bytes;
} gltf_metadata;

typedef struct gltf_transfer_record {
    char *reference;
    char *resolved_url;
    char *effective_url;
    unsigned char *data;
    size_t size;
    sulfur_status status;
    bool external;
    bool from_cache;
    char failure_reason[192];
} gltf_transfer_record;

typedef struct gltf_remote_scene {
    sulfur_http_configuration http;
    bool (*cancelled)(void *user);
    void *cancel_user;
    uint64_t deadline_ms;
    const char *label;
    char source_url[512];
    char effective_url[512];
    size_t scene_selection;
    double load_ms;
    sulfur_scene_document_diagnostic diagnostic;
    sulfur_scene_document *document;
    gltf_metadata metadata;
    gltf_transfer_record *transfers;
    size_t transfer_count;
    size_t transfer_capacity;
    size_t cached_bytes;
    size_t total_downloaded_bytes;
    size_t external_requests;
    size_t cache_hits;
} gltf_remote_scene;

void gltf_remote_http_config(sulfur_http_configuration *config);

bool gltf_extension_supported(const char *name);
const char *const *gltf_supported_extensions(size_t *count);

sulfur_status gltf_catalog_init_fallback(gltf_catalog *catalog, const char *base_url);
sulfur_status gltf_catalog_parse_json(const char *json, size_t size, const char *base_url, gltf_catalog *catalog);
sulfur_status gltf_catalog_fetch(const sulfur_http_configuration *http, const char *index_url,
    bool (*cancelled)(void *), void *cancel_user, gltf_catalog *catalog, char diagnostic[256]);
bool gltf_catalog_model_url(const gltf_catalog *catalog, size_t model_index, size_t variant_index,
    char *buffer, size_t capacity);
size_t gltf_catalog_find_model(const gltf_catalog *catalog, const char *query);
size_t gltf_catalog_find_variant(const gltf_catalog_entry *entry, const char *preferred);
void gltf_catalog_destroy(gltf_catalog *catalog);

sulfur_status gltf_metadata_parse(const void *data, size_t size, gltf_metadata *out);
void gltf_metadata_destroy(gltf_metadata *meta);

sulfur_status gltf_remote_open(gltf_remote_scene *scene, const char *location, size_t scene_selection);
sulfur_status gltf_remote_reopen_scene(gltf_remote_scene *scene, size_t scene_selection);
void gltf_remote_close(gltf_remote_scene *scene);

#endif
