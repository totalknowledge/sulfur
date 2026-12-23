#ifndef SULFUR_FORMAT_ASSET_IO_INTERNAL_H
#define SULFUR_FORMAT_ASSET_IO_INTERNAL_H

#include <sulfur/format/asset.h>
#include <sulfur/cache.h>
#include <sulfur/network.h>
#include <time.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <stdint.h>

typedef intptr_t ssize_t;
#define S_ISREG(mode) (((mode) & _S_IFMT) == _S_IFREG)
#define O_DIRECTORY 0x100000
#define O_NOFOLLOW 0x200000
#define O_CLOEXEC _O_NOINHERIT
#define O_NONBLOCK 0
int asset_open_windows(const char *path, int flags);
char *asset_canonical_windows(const char *path, char *buffer);
#define realpath asset_canonical_windows
#define open asset_open_windows
#endif

bool asset_same_version(const struct stat *a, const struct stat *b);

typedef struct asset_deadline {
    struct timespec start;
    uint32_t duration_ms;
    bool running;
    bool (*cancelled)(void *user);
    void *user;
} asset_deadline;

typedef struct asset_budget {
    sulfur_asset_limits limits;
    asset_deadline deadline;
    size_t requests, external, embedded, retained, temporary;
} asset_budget;

typedef struct asset_uri_policy {
    const char *source, *root;
    sulfur_asset_resolve_relative_function relative;
    sulfur_asset_resolve_function legacy;
    void *user;
    bool filesystem;
} asset_uri_policy;

typedef struct asset_uri_resource {
    sulfur_asset_resource resource;
    const char *resolved, *effective;
    char *local_location;
} asset_uri_resource;

sulfur_status asset_external_uri(asset_budget *budget, const asset_uri_policy *policy,
    const char *uri, size_t minimum, size_t capacity, asset_uri_resource *out, sulfur_asset_diagnostic *diagnostic);

asset_deadline asset_deadline_start(uint32_t duration_ms, bool (*cancelled)(void *), void *user);
sulfur_asset_failure asset_deadline_check(const asset_deadline *deadline);
static inline sulfur_status asset_deadline_status(const asset_deadline *deadline)
{
    switch (asset_deadline_check(deadline)) {
    case SULFUR_ASSET_TIMEOUT: return SULFUR_STATUS_INVALID_RANGE;
    case SULFUR_ASSET_CANCELLED: return SULFUR_STATUS_RESOURCE_BUSY;
    default: return SULFUR_STATUS_SUCCESS;
    }
}
bool asset_charge(size_t *used, size_t amount, size_t limit);
const char *asset_relative_path(const char *root, const char *canonical);
char *asset_parent_directory(const char *path);
int asset_hex_digit(unsigned char digit);
static inline uint32_t asset_read_le(const uint8_t *bytes, size_t size)
{
    uint32_t value = 0;
    for (size_t i = 0; i < size; ++i) {
        value |= (uint32_t)bytes[i] << (8U * i);
    }
    return value;
}
sulfur_status asset_diagnostic(sulfur_asset_diagnostic *diagnostic, sulfur_asset_failure kind,
    sulfur_status status, const char *reason);
sulfur_status asset_resolve(const char *source, const char *reference, size_t limit, bool allow_empty,
    sulfur_asset_resolve_relative_function relative, sulfur_asset_resolve_function legacy, void *user,
    sulfur_asset_resource *resource, sulfur_asset_location *location, sulfur_asset_diagnostic *diagnostic);

typedef struct asset_load_scope {
    sulfur_cache *cache;
    sulfur_cache_entry *alias;
    uint32_t class_id;
    const asset_deadline *deadline;
    const sulfur_http_configuration *http, *cache_http;
    sulfur_asset_location *failure;
    size_t limit;
    const char *source, *root, *previous_root;
    const asset_deadline *previous_deadline;
    bool network_references;
} asset_load_scope;

sulfur_status asset_file_uri_path(const char *uri, char **path);
bool asset_location_is_uri(const char *location);
bool asset_location_is_remote(const char *location);
bool asset_location_available(const char *location);
bool asset_scope_begin(asset_load_scope *scope);
void asset_scope_end(asset_load_scope *scope, bool owner);
sulfur_asset_cache *asset_cache_capture(void);
bool asset_cache_active(void);
bool asset_scope_allows_network(void);
typedef struct asset_cache_derivation {
    sulfur_status (*create)(void *user, void **object, size_t *bytes);
    sulfur_status (*retain)(const void *object, void **reference);
    void (*release)(void *object);
    bool track_resources;
} asset_cache_derivation;
sulfur_status asset_cache_derive(const sulfur_asset_resource *source, const char *variant,
    const asset_cache_derivation *derivation, void *user, void **object);
const sulfur_asset_resource *asset_cache_set_document_source(const sulfur_asset_resource *resource);
const sulfur_asset_resource *asset_cache_document_source(const void *data, size_t size);
void asset_cache_note_resource(const sulfur_asset_resource *resource);
sulfur_status asset_load_location(const char *path, size_t max_bytes, const asset_deadline *deadline,
    sulfur_asset_resource *resource, sulfur_asset_location *location);
sulfur_status asset_resolve_location(const char *source, const char *reference, size_t max_bytes,
    void *user, sulfur_asset_resource *resource, sulfur_asset_location *location);
sulfur_status filesystem_resource(asset_budget *budget, const asset_uri_policy *policy,
    const char *uri, size_t limit, asset_uri_resource *destination, sulfur_asset_diagnostic *diagnostic);

typedef enum asset_path_result {
    ASSET_PATH_VALID,
    ASSET_PATH_INVALID,
    ASSET_PATH_ESCAPES_ROOT,
    ASSET_PATH_EMPTY,
} asset_path_result;

typedef enum asset_read_error {
    ASSET_READ_OK,
    ASSET_READ_OPEN,
    ASSET_READ_REGULAR,
    ASSET_READ_LIMIT,
    ASSET_READ_ALLOCATE,
    ASSET_READ_CHANGED,
} asset_read_error;

asset_path_result asset_normalize_path(char *output, const char *path, size_t prefix,
    bool parent_components, bool backslash_separator);
void asset_release_buffer(const void *data, void *user);
asset_read_error asset_read_file(int fd, size_t limit, bool allow_empty,
    void **out, size_t *size);
int open_asset(int root, char *path);
sulfur_status asset_file_resource(int fd, size_t limit, bool allow_empty,
    const asset_deadline *deadline, sulfur_asset_resource *resource, sulfur_asset_diagnostic *diagnostic);
sulfur_status asset_file_resource_cached(int fd, const char *path, size_t limit, bool allow_empty,
    const asset_deadline *deadline, sulfur_asset_resource *resource, sulfur_asset_diagnostic *diagnostic);

sulfur_status asset_data_uri_decode(const char *uri, size_t max_bytes, char media[64],
    uint8_t **bytes, size_t *size, size_t *allocation);
sulfur_status asset_data_uri_decode_until(const char *uri, size_t max_bytes, char media[64],
    uint8_t **bytes, size_t *size, size_t *allocation, const asset_deadline *deadline);

sulfur_status sulfur_data_uri_decode(const char *uri, size_t max_bytes,
                                     char media_out[64], uint8_t **bytes_out,
                                     size_t *length_out);

#endif
