#ifndef SULFUR_CACHE_H
#define SULFUR_CACHE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sulfur/status.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_cache sulfur_cache;
typedef struct sulfur_cache_entry sulfur_cache_entry;

typedef struct sulfur_cache_class {
    const char *name;
    sulfur_status (*load)(void *user, sulfur_cache *cache, sulfur_cache_entry *entry,
        const char *key, void **object, size_t *bytes);
    sulfur_status (*destroy)(void *user, void *object);
    void *user;
} sulfur_cache_class;

typedef struct sulfur_cache_desc {
    size_t budget_bytes;
} sulfur_cache_desc;

typedef struct sulfur_cache_stats {
    size_t budget_bytes, retained_bytes;
    size_t class_count, entry_count, acquired_entries, idle_entries;
    size_t loading_entries, stale_entries, pending_entries;
    bool over_budget;
} sulfur_cache_stats;

/* Serialize all calls per cache. A NULL descriptor or a zero byte budget means unlimited.
 * The cache copies class names and opaque keys. Class user data remains caller-owned. */
sulfur_status sulfur_cache_create(const sulfur_cache_desc *desc, sulfur_cache **cache);
sulfur_status sulfur_cache_register_class(sulfur_cache *cache, const sulfur_cache_class *cls, uint32_t *class_id);

/* Acquire and retain add caller references. Release only caller references.
 * Object and version are valid while the entry is acquired or held by a dependency edge.
 * A loader may acquire other entries and attach dependencies to the entry it is loading.
 * Recursive acquisition of a key being loaded fails with INVALID_ARGUMENT.
 * The cache owns every non-NULL object a loader returns, including partial results on failure.
 * Successful loads must supply an object. Successful destroys relinquish ownership.
 * A failed destroy leaves the object valid for a later retry. Callbacks may inspect stats.
 * Destroy callbacks may release held entries. Invalidation, collection, and teardown
 * run outside callbacks. Acquire and class registration are unavailable inside destroy callbacks. */
sulfur_status sulfur_cache_acquire(sulfur_cache *cache, uint32_t class_id, const char *key, sulfur_cache_entry **entry);
void *sulfur_cache_entry_object(const sulfur_cache_entry *entry);
uint64_t sulfur_cache_entry_version(const sulfur_cache_entry *entry);
void sulfur_cache_retain(sulfur_cache_entry *entry);
void sulfur_cache_release(sulfur_cache_entry *entry);

/* Both entries belong to the same cache. Add an edge during load or between acquired,
 * current entries. The edge holds its own dependency reference. Duplicate edges are
 * idempotent and cycles are rejected. Invalidation retires a key and all its dependents.
 * Existing acquisitions remain valid and a subsequent acquire loads a newer version.
 * Invalidating an uncached key succeeds without loading it. */
sulfur_status sulfur_cache_add_dependency(sulfur_cache_entry *dependent, sulfur_cache_entry *dependency);
sulfur_status sulfur_cache_invalidate(sulfur_cache *cache, uint32_t class_id, const char *key);

/* Collect retries pending destroys once per call and evicts idle entries in least recently
 * used order. It returns RESOURCE_BUSY while destruction is deferred, or the first other
 * failure. Acquired and dependency-held objects may keep usage above the byte budget.
 * Retained bytes include deferred objects and saturate at SIZE_MAX. */
sulfur_status sulfur_cache_collect(sulfur_cache *cache);
sulfur_status sulfur_cache_get_stats(const sulfur_cache *cache, sulfur_cache_stats *stats);

/* Acquisitions make destroy return RESOURCE_BUSY before teardown begins. Once teardown
 * begins, collect or retry destroy until success. The cache is freed only on success. */
sulfur_status sulfur_cache_destroy(sulfur_cache *cache);

#ifdef __cplusplus
}
#endif

#endif
