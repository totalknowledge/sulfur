#include <sulfur/cache.h>

#include <stdlib.h>
#include <string.h>

enum cache_entry_state {
    CACHE_LOADING,
    CACHE_LIVE,
    CACHE_STALE,
    CACHE_PENDING,
};

struct cache_queue {
    sulfur_cache_entry *first, *last;
};

struct cache_edge {
    sulfur_cache_entry *dependent, *dependency;
    struct cache_edge *next_dependency, *next_dependent, **previous_dependent;
};

struct sulfur_cache_entry {
    sulfur_cache *cache;
    sulfur_cache_entry *next, **previous, *hash_next;
    sulfur_cache_entry *queue_next, *queue_previous, *walk_next;
    struct cache_queue *queue;
    struct cache_edge *dependencies, *dependents;
    void *object;
    size_t bytes, references;
    uint64_t hash, version;
    uint32_t class_id;
    enum cache_entry_state state;
    bool visited;
    char key[];
};

struct sulfur_cache {
    sulfur_cache_class *classes;
    size_t class_count, class_capacity;
    sulfur_cache_entry **buckets;
    size_t bucket_count, current_count;
    sulfur_cache_entry *entries;
    struct cache_queue idle, ready, pending;
    size_t budget, bytes, byte_carries, loading;
    uint64_t version;
    bool closing, destroying_object;
};

static uint64_t hash_key(uint32_t class_id, const char *key)
{
    uint64_t hash = UINT64_C(14695981039346656037) ^ class_id;
    for (const unsigned char *byte = (const unsigned char *)key; *byte != 0; ++byte) {
        hash = (hash ^ *byte) * UINT64_C(1099511628211);
    }
    return hash;
}

static sulfur_cache_entry **entry_slot(sulfur_cache *cache, uint64_t hash, uint32_t class_id, const char *key)
{
    sulfur_cache_entry **slot = &cache->buckets[hash & (cache->bucket_count-1)];
    while (*slot != NULL && ((*slot)->hash != hash || (*slot)->class_id != class_id || strcmp((*slot)->key,key) != 0)) {
        slot = &(*slot)->hash_next;
    }
    return slot;
}

static sulfur_status reserve_bucket(sulfur_cache *cache)
{
    if (cache->bucket_count != 0 && cache->current_count < cache->bucket_count-cache->bucket_count/4) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (cache->bucket_count > SIZE_MAX / sizeof(*cache->buckets) / 2) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t count = cache->bucket_count != 0 ? cache->bucket_count * 2 : 16;
    sulfur_cache_entry **buckets = calloc(count,sizeof(*buckets));
    if (buckets == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (size_t i = 0; i < cache->bucket_count; ++i) {
        sulfur_cache_entry *entry = cache->buckets[i];
        while (entry != NULL) {
            sulfur_cache_entry *next = entry->hash_next;
            const size_t slot = entry->hash & (count-1);
            entry->hash_next = buckets[slot];
            buckets[slot] = entry;
            entry = next;
        }
    }
    free(cache->buckets);
    cache->buckets = buckets;
    cache->bucket_count = count;
    return SULFUR_STATUS_SUCCESS;
}

static void unqueue(sulfur_cache_entry *entry)
{
    struct cache_queue *queue = entry->queue;
    if (queue == NULL) {
        return;
    }
    if (entry->queue_previous != NULL) {
        entry->queue_previous->queue_next = entry->queue_next;
    } else {
        queue->first = entry->queue_next;
    }
    if (entry->queue_next != NULL) {
        entry->queue_next->queue_previous = entry->queue_previous;
    } else {
        queue->last = entry->queue_previous;
    }
    entry->queue = NULL;
    entry->queue_previous = entry->queue_next = NULL;
}

static void enqueue(struct cache_queue *queue, sulfur_cache_entry *entry)
{
    unqueue(entry);
    entry->queue = queue;
    entry->queue_previous = queue->last;
    if (queue->last != NULL) {
        queue->last->queue_next = entry;
    } else {
        queue->first = entry;
    }
    queue->last = entry;
}

static bool held(const sulfur_cache_entry *entry)
{
    return entry != NULL && (entry->references != 0 || entry->dependents != NULL);
}

static void queue_unreferenced(sulfur_cache_entry *entry)
{
    if (held(entry)) {
        return;
    }
    if (entry->state == CACHE_LIVE) {
        enqueue(&entry->cache->idle,entry);
    } else if (entry->state == CACHE_STALE) {
        enqueue(&entry->cache->ready,entry);
    }
}

static void retire(sulfur_cache_entry *entry)
{
    sulfur_cache *cache = entry->cache;
    sulfur_cache_entry **slot = entry_slot(cache,entry->hash,entry->class_id,entry->key);
    *slot = entry->hash_next;
    entry->hash_next = NULL;
    --cache->current_count;
    entry->state = CACHE_STALE;
    queue_unreferenced(entry);
}

static bool over_budget(const sulfur_cache *cache)
{
    return cache->budget != 0 && (cache->byte_carries != 0 || cache->bytes > cache->budget);
}

static sulfur_status destroy_entry(sulfur_cache *cache, sulfur_cache_entry *entry)
{
    unqueue(entry);
    if (entry->object != NULL) {
        const sulfur_cache_class *cls = &cache->classes[entry->class_id];
        cache->destroying_object = true;
        const sulfur_status status = cls->destroy(cls->user,entry->object);
        cache->destroying_object = false;
        if (status != SULFUR_STATUS_SUCCESS) {
            entry->state = CACHE_PENDING;
            enqueue(&cache->pending,entry);
            return status;
        }
    }

    while (entry->dependencies != NULL) {
        struct cache_edge *edge = entry->dependencies;
        entry->dependencies = edge->next_dependency;
        *edge->previous_dependent = edge->next_dependent;
        if (edge->next_dependent != NULL) {
            edge->next_dependent->previous_dependent = edge->previous_dependent;
        }
        queue_unreferenced(edge->dependency);
        free(edge);
    }
    cache->byte_carries -= cache->bytes < entry->bytes;
    cache->bytes -= entry->bytes;
    *entry->previous = entry->next;
    if (entry->next != NULL) {
        entry->next->previous = entry->previous;
    }
    free(entry);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status drain(sulfur_cache *cache, bool retry)
{
    sulfur_status failure = SULFUR_STATUS_SUCCESS;
    if (retry) {
        sulfur_cache_entry *last = cache->pending.last;
        while (cache->pending.first != NULL) {
            const bool done = cache->pending.first == last;
            const sulfur_status status = destroy_entry(cache,cache->pending.first);
            if (status != SULFUR_STATUS_SUCCESS && status != SULFUR_STATUS_RESOURCE_BUSY &&
                failure == SULFUR_STATUS_SUCCESS) {
                failure = status;
            }
            if (done) {
                break;
            }
        }
    }
    while (cache->ready.first != NULL || (over_budget(cache) && cache->idle.first != NULL)) {
        if (cache->ready.first == NULL) {
            retire(cache->idle.first);
        }
        const sulfur_status status = destroy_entry(cache,cache->ready.first);
        if (status != SULFUR_STATUS_SUCCESS && status != SULFUR_STATUS_RESOURCE_BUSY && failure == SULFUR_STATUS_SUCCESS) {
            failure = status;
        }
    }
    if (failure != SULFUR_STATUS_SUCCESS) {
        return failure;
    }
    return cache->pending.first == NULL ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_RESOURCE_BUSY;
}

static void walk_append(sulfur_cache_entry **tail, sulfur_cache_entry *entry)
{
    if (!entry->visited) {
        entry->visited = true;
        (*tail)->walk_next = entry;
        *tail = entry;
    }
}

static void walk_reset(sulfur_cache_entry *entry)
{
    while (entry != NULL) {
        sulfur_cache_entry *next = entry->walk_next;
        entry->walk_next = NULL;
        entry->visited = false;
        entry = next;
    }
}

sulfur_status sulfur_cache_create(const sulfur_cache_desc *desc, sulfur_cache **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = calloc(1,sizeof(**out));
    if (*out == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    (*out)->budget = desc != NULL ? desc->budget_bytes : 0;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_cache_register_class(sulfur_cache *cache, const sulfur_cache_class *cls, uint32_t *class_id)
{
    if (cache == NULL || cls == NULL || cls->name == NULL || cls->name[0] == '\0' || cls->load == NULL ||
        cls->destroy == NULL || class_id == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (cache->closing || cache->destroying_object) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (cache->class_count == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (cache->class_count == cache->class_capacity) {
        if (cache->class_capacity > SIZE_MAX / sizeof(*cache->classes) / 2) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        const size_t capacity = cache->class_capacity != 0 ? cache->class_capacity * 2 : 4;
        sulfur_cache_class *classes = realloc(cache->classes,capacity * sizeof(*classes));
        if (classes == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        cache->classes = classes;
        cache->class_capacity = capacity;
    }
    const size_t size = strlen(cls->name)+1;
    char *name = malloc(size);
    if (name == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(name,cls->name,size);
    sulfur_cache_class *registered = &cache->classes[cache->class_count];
    *registered = *cls;
    registered->name = name;
    *class_id = (uint32_t)cache->class_count++;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_cache_acquire(sulfur_cache *cache, uint32_t class_id, const char *key, sulfur_cache_entry **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (cache == NULL || class_id >= cache->class_count || key == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (cache->closing || cache->destroying_object) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    const uint64_t hash = hash_key(class_id,key);
    sulfur_cache_entry *entry = cache->bucket_count != 0 ? *entry_slot(cache,hash,class_id,key) : NULL;
    if (entry != NULL) {
        if (entry->state == CACHE_LOADING) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (entry->references == SIZE_MAX) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        unqueue(entry);
        ++entry->references;
        *out = entry;
        return SULFUR_STATUS_SUCCESS;
    }
    if (UINT64_MAX-cache->version <= cache->loading) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_status status = reserve_bucket(cache);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const size_t key_size = strlen(key)+1;
    if (key_size > SIZE_MAX - sizeof(*entry)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    entry = calloc(1,sizeof(*entry)+key_size);
    if (entry == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    entry->cache = cache;
    entry->class_id = class_id;
    entry->hash = hash;
    entry->state = CACHE_LOADING;
    memcpy(entry->key,key,key_size);
    sulfur_cache_entry **slot = entry_slot(cache,hash,class_id,entry->key);
    *slot = entry;
    ++cache->current_count;
    entry->next = cache->entries;
    entry->previous = &cache->entries;
    if (entry->next != NULL) {
        entry->next->previous = &entry->next;
    }
    cache->entries = entry;

    const sulfur_cache_class cls = cache->classes[class_id];
    ++cache->loading;
    status = cls.load(cls.user,cache,entry,entry->key,&entry->object,&entry->bytes);
    --cache->loading;
    if (entry->object == NULL) {
        entry->bytes = 0;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    cache->byte_carries += entry->bytes > SIZE_MAX-cache->bytes;
    cache->bytes += entry->bytes;
    if (status == SULFUR_STATUS_SUCCESS) {
        entry->state = CACHE_LIVE;
        entry->references = 1;
        entry->version = ++cache->version;
        *out = entry;
    } else {
        retire(entry);
    }
    if (cache->loading == 0) {
        (void)drain(cache,false);
    }
    return status;
}

void *sulfur_cache_entry_object(const sulfur_cache_entry *entry)
{
    return held(entry) ? entry->object : NULL;
}

uint64_t sulfur_cache_entry_version(const sulfur_cache_entry *entry)
{
    return held(entry) ? entry->version : 0;
}

void sulfur_cache_retain(sulfur_cache_entry *entry)
{
    if (held(entry) && entry->references < SIZE_MAX) {
        ++entry->references;
    }
}

void sulfur_cache_release(sulfur_cache_entry *entry)
{
    if (entry == NULL || entry->references == 0 || --entry->references != 0) {
        return;
    }
    sulfur_cache *cache = entry->cache;
    queue_unreferenced(entry);
    if (cache->loading == 0 && !cache->destroying_object) {
        (void)drain(cache,false);
    }
}

sulfur_status sulfur_cache_add_dependency(sulfur_cache_entry *dependent, sulfur_cache_entry *dependency)
{
    if (dependent == NULL || dependency == NULL || dependent == dependency || dependent->cache != dependency->cache ||
        (dependent->state != CACHE_LOADING && (dependent->state != CACHE_LIVE || dependent->references == 0)) ||
        dependency->state != CACHE_LIVE || dependency->references == 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (dependent->cache->destroying_object) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    for (struct cache_edge *edge = dependent->dependencies; edge != NULL; edge = edge->next_dependency) {
        if (edge->dependency == dependency) {
            return SULFUR_STATUS_SUCCESS;
        }
    }
    if (dependent->dependents != NULL) {
        sulfur_cache_entry *tail = dependency;
        dependency->visited = true;
        for (sulfur_cache_entry *entry = dependency; entry != NULL && !dependent->visited; entry = entry->walk_next) {
            for (struct cache_edge *edge = entry->dependencies; edge != NULL; edge = edge->next_dependency) {
                walk_append(&tail,edge->dependency);
            }
        }
        const bool cyclic = dependent->visited;
        walk_reset(dependency);
        if (cyclic) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    struct cache_edge *edge = malloc(sizeof(*edge));
    if (edge == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *edge = (struct cache_edge){.dependent = dependent, .dependency = dependency,
        .next_dependency = dependent->dependencies, .next_dependent = dependency->dependents,
        .previous_dependent = &dependency->dependents};
    if (edge->next_dependent != NULL) {
        edge->next_dependent->previous_dependent = &edge->next_dependent;
    }
    dependent->dependencies = dependency->dependents = edge;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_cache_invalidate(sulfur_cache *cache, uint32_t class_id, const char *key)
{
    if (cache == NULL || class_id >= cache->class_count || key == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_cache_entry *root = cache->bucket_count != 0 ? *entry_slot(cache,hash_key(class_id,key),class_id,key) : NULL;
    if (root == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (cache->closing || cache->loading != 0 || cache->destroying_object) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_cache_entry *tail = root;
    root->visited = true;
    for (sulfur_cache_entry *entry = root; entry != NULL; entry = entry->walk_next) {
        if (entry->state == CACHE_LIVE) {
            retire(entry);
        }
        for (struct cache_edge *edge = entry->dependents; edge != NULL; edge = edge->next_dependent) {
            walk_append(&tail,edge->dependent);
        }
    }
    walk_reset(root);
    const sulfur_status status = drain(cache,false);
    return status == SULFUR_STATUS_RESOURCE_BUSY ? SULFUR_STATUS_SUCCESS : status;
}

sulfur_status sulfur_cache_collect(sulfur_cache *cache)
{
    if (cache == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (cache->loading != 0 || cache->destroying_object) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    return drain(cache,true);
}

sulfur_status sulfur_cache_get_stats(const sulfur_cache *cache, sulfur_cache_stats *stats)
{
    if (cache == NULL || stats == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *stats = (sulfur_cache_stats){.budget_bytes = cache->budget,
        .retained_bytes = cache->byte_carries != 0 ? SIZE_MAX : cache->bytes,
        .class_count = cache->class_count, .over_budget = over_budget(cache)};
    for (const sulfur_cache_entry *entry = cache->entries; entry != NULL; entry = entry->next) {
        ++stats->entry_count;
        stats->acquired_entries += entry->references != 0;
        stats->idle_entries += entry->queue == &cache->idle;
        stats->loading_entries += entry->state == CACHE_LOADING;
        stats->stale_entries += entry->state == CACHE_STALE;
        stats->pending_entries += entry->state == CACHE_PENDING;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_cache_destroy(sulfur_cache *cache)
{
    if (cache == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (cache->loading != 0 || cache->destroying_object) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (!cache->closing) {
        for (sulfur_cache_entry *entry = cache->entries; entry != NULL; entry = entry->next) {
            if (entry->references != 0) {
                return SULFUR_STATUS_RESOURCE_BUSY;
            }
        }
        cache->closing = true;
        for (sulfur_cache_entry *entry = cache->entries; entry != NULL; entry = entry->next) {
            if (entry->state == CACHE_LIVE) {
                retire(entry);
            }
        }
    }
    (void)sulfur_cache_collect(cache);
    if (cache->entries != NULL) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    for (size_t i = 0; i < cache->class_count; ++i) {
        free((void *)cache->classes[i].name);
    }
    free(cache->classes);
    free(cache->buckets);
    free(cache);
    return SULFUR_STATUS_SUCCESS;
}
