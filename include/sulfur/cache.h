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

typedef struct sulfur_cache_description {
    size_t budget_bytes;
} sulfur_cache_description;

typedef struct sulfur_cache_stats {
    size_t budget_bytes, retained_bytes;
    size_t class_count, entry_count, acquired_entries, idle_entries;
    size_t loading_entries, stale_entries, pending_entries;
    bool over_budget;
} sulfur_cache_stats;

sulfur_status sulfur_cache_create(const sulfur_cache_description *desc, sulfur_cache **cache);
sulfur_status sulfur_cache_register_class(sulfur_cache *cache, const sulfur_cache_class *cls, uint32_t *class_id);

sulfur_status sulfur_cache_acquire(sulfur_cache *cache, uint32_t class_id, const char *key, sulfur_cache_entry **entry);
sulfur_status sulfur_cache_lookup(sulfur_cache *cache, uint32_t class_id, const char *key, sulfur_cache_entry **entry);
void *sulfur_cache_entry_object(const sulfur_cache_entry *entry);
uint64_t sulfur_cache_entry_version(const sulfur_cache_entry *entry);
void sulfur_cache_retain(sulfur_cache_entry *entry);
void sulfur_cache_release(sulfur_cache_entry *entry);

sulfur_status sulfur_cache_add_dependency(sulfur_cache_entry *dependent, sulfur_cache_entry *dependency);
sulfur_status sulfur_cache_invalidate(sulfur_cache *cache, uint32_t class_id, const char *key);
typedef bool (*sulfur_cache_match_function)(const char *key, const void *object, void *user);
sulfur_status sulfur_cache_invalidate_matching(sulfur_cache *cache, uint32_t class_id,
    sulfur_cache_match_function matches, void *user, bool match_aliases);

sulfur_status sulfur_cache_collect(sulfur_cache *cache);
sulfur_status sulfur_cache_get_stats(const sulfur_cache *cache, sulfur_cache_stats *stats);

sulfur_status sulfur_cache_destroy(sulfur_cache *cache);

#ifdef __cplusplus
}
#endif

#endif
