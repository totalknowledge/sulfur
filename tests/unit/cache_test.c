#include <sulfur/cache.h>

#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <cmocka.h>

#define OK SULFUR_STATUS_SUCCESS
#define BUSY SULFUR_STATUS_RESOURCE_BUSY
#define INVALID SULFUR_STATUS_INVALID_ARGUMENT
#define OOM SULFUR_STATUS_ALLOCATION_FAILED

#ifdef __linux__
static size_t allocations_until_failure = SIZE_MAX;

void *__real_malloc(size_t size);
void *__real_calloc(size_t count, size_t size);
void *__real_realloc(void *data, size_t size);

static bool fail_allocation(void)
{
    return allocations_until_failure != SIZE_MAX && allocations_until_failure-- == 0;
}

void *__wrap_malloc(size_t size)
{
    return fail_allocation() ? NULL : __real_malloc(size);
}

void *__wrap_calloc(size_t count, size_t size)
{
    return fail_allocation() ? NULL : __real_calloc(count,size);
}

void *__wrap_realloc(void *data, size_t size)
{
    return fail_allocation() ? NULL : __real_realloc(data,size);
}
#endif

struct fixture {
    uint32_t class_id;
    const char *busy_key;
    sulfur_status destroy_failure;
    size_t loads, destroyed, attempts;
    bool huge;
    char order[12][24];
};

struct payload {
    char key[24];
    size_t serial;
};

static sulfur_status add_key(struct fixture *f, sulfur_cache *cache, sulfur_cache_entry *parent, const char *key)
{
    sulfur_cache_entry *dependency;
    sulfur_status status = sulfur_cache_acquire(cache,f->class_id,key,&dependency);
    if (status == OK) {
        status = sulfur_cache_add_dependency(parent,dependency);
        sulfur_cache_release(dependency);
    }
    return status;
}

static sulfur_status load_object(void *user, sulfur_cache *cache, sulfur_cache_entry *entry, const char *key,
    void **object, size_t *bytes)
{
    struct fixture *f = user;
    const char *dependency = NULL;
    if (strcmp(key,"bundle") == 0) {
        if (sulfur_cache_invalidate(cache,f->class_id,"uncached") != OK) {
            return INVALID;
        }
        sulfur_status status = add_key(f,cache,entry,"image");
        if (status != OK) {
            return status;
        }
        dependency = "texture";
    } else if (strcmp(key,"texture") == 0 || strcmp(key,"partial") == 0) {
        dependency = "image";
    } else if (strcmp(key,"image") == 0) {
        dependency = "bytes";
    } else if (strcmp(key,"recursive-a") == 0) {
        dependency = "recursive-b";
    } else if (strcmp(key,"recursive-b") == 0) {
        dependency = "recursive-a";
    } else if (strcmp(key,"empty-result") == 0) {
        return OK;
    }
    if (dependency != NULL) {
        sulfur_status status = add_key(f,cache,entry,dependency);
        if (status != OK) {
            return status;
        }
    }
    struct payload *value = malloc(sizeof(*value));
    if (value == NULL) {
        return OOM;
    }
    *value = (struct payload){.serial = ++f->loads};
    snprintf(value->key,sizeof(value->key),"%s",key);
    *object = value;
    *bytes = f->huge ? SIZE_MAX : 4;
    return strcmp(key,"partial") == 0 ? SULFUR_STATUS_TRANSFER_FAILED : OK;
}

static sulfur_status destroy_object(void *user, void *object)
{
    struct fixture *f = user;
    struct payload *value = object;
    ++f->attempts;
    if (f->busy_key != NULL && strcmp(value->key,f->busy_key) == 0) {
        return f->destroy_failure != OK ? f->destroy_failure : BUSY;
    }
    if (f->destroyed < sizeof(f->order)/sizeof(f->order[0])) {
        memcpy(f->order[f->destroyed],value->key,sizeof(value->key));
    }
    ++f->destroyed;
    free(value);
    return OK;
}

static sulfur_cache *create(struct fixture *f, size_t budget)
{
    sulfur_cache *cache;
    assert_int_equal(sulfur_cache_create(&(sulfur_cache_desc){budget},&cache),OK);
    const sulfur_cache_class cls = {.name = "fixture", .load = load_object, .destroy = destroy_object, .user = f};
    assert_int_equal(sulfur_cache_register_class(cache,&cls,&f->class_id),OK);
    return cache;
}

static sulfur_cache_entry *acquire(sulfur_cache *cache, const struct fixture *f, const char *key)
{
    sulfur_cache_entry *entry;
    assert_int_equal(sulfur_cache_acquire(cache,f->class_id,key,&entry),OK);
    assert_non_null(sulfur_cache_entry_object(entry));
    return entry;
}

static sulfur_cache_stats stats(const sulfur_cache *cache)
{
    sulfur_cache_stats value;
    assert_int_equal(sulfur_cache_get_stats(cache,&value),OK);
    return value;
}

static void test_references_keys_and_classes(void **state)
{
    (void)state;
    struct fixture first = {0}, second = {0};
    sulfur_cache *cache = create(&first,0);
    char class_name[] = "transient";
    sulfur_cache_class cls = {.name = class_name, .load = load_object, .destroy = destroy_object, .user = &second};
    assert_int_equal(sulfur_cache_register_class(cache,&cls,&second.class_id),OK);
    assert_int_not_equal(first.class_id,second.class_id);
    class_name[0] = '?';

    char key[] = "@opaque:key";
    sulfur_cache_entry *entry = acquire(cache,&first,key);
    const uint64_t original_version = sulfur_cache_entry_version(entry);
    key[0] = '?';
    sulfur_cache_entry *same = acquire(cache,&first,"@opaque:key");
    sulfur_cache_entry *other = acquire(cache,&second,"@opaque:key");
    assert_ptr_equal(entry,same);
    assert_ptr_not_equal(entry,other);
    assert_int_equal(first.loads,1);
    assert_int_equal(second.loads,1);
    assert_int_equal(stats(cache).acquired_entries,2);
    sulfur_cache_retain(entry);

    sulfur_cache_release(same);
    sulfur_cache_release(entry);
    sulfur_cache_release(other);
    assert_int_equal(sulfur_cache_destroy(cache),BUSY);
    assert_int_equal(first.destroyed,0);
    assert_int_equal(second.destroyed,0);
    sulfur_cache_release(entry);
    assert_int_equal(stats(cache).idle_entries,2);

    assert_int_equal(sulfur_cache_invalidate(cache,first.class_id,"missing"),OK);
    assert_int_equal(first.loads,1);
    assert_int_equal(sulfur_cache_invalidate(cache,first.class_id,"@opaque:key"),OK);
    assert_int_equal(first.destroyed,1);
    assert_int_equal(second.destroyed,0);
    entry = acquire(cache,&first,"@opaque:key");
    assert_true(sulfur_cache_entry_version(entry) > original_version);
    sulfur_cache_release(entry);
    assert_int_equal(sulfur_cache_destroy(cache),OK);
    assert_int_equal(first.destroyed,2);
    assert_int_equal(second.destroyed,1);
}

static void test_transitive_invalidation(void **state)
{
    (void)state;
    struct fixture f = {0}, foreign = {0};
    sulfur_cache *cache = create(&f,0), *other_cache = create(&foreign,0);
    sulfur_cache_entry *bundle = acquire(cache,&f,"bundle");
    sulfur_cache_entry *texture = acquire(cache,&f,"texture");
    sulfur_cache_entry *image = acquire(cache,&f,"image");
    sulfur_cache_entry *bytes = acquire(cache,&f,"bytes");
    sulfur_cache_entry *unrelated = acquire(cache,&f,"unrelated");
    sulfur_cache_entry *outside = acquire(other_cache,&foreign,"outside");
    assert_int_equal(f.loads,5);
    assert_int_equal(sulfur_cache_add_dependency(bundle,image),OK);
    assert_int_equal(sulfur_cache_add_dependency(bytes,bundle),INVALID);
    assert_int_equal(sulfur_cache_add_dependency(image,image),INVALID);
    assert_int_equal(sulfur_cache_add_dependency(outside,image),INVALID);
    sulfur_cache_release(outside);
    assert_int_equal(sulfur_cache_destroy(other_cache),OK);

    void *old_bundle = sulfur_cache_entry_object(bundle);
    const uint64_t old_texture_version = sulfur_cache_entry_version(texture);
    const uint64_t old_bundle_version = sulfur_cache_entry_version(bundle);
    void *old_bytes = sulfur_cache_entry_object(bytes);
    const uint64_t old_bytes_version = sulfur_cache_entry_version(bytes);
    sulfur_cache_release(texture);
    sulfur_cache_release(image);
    sulfur_cache_release(bytes);
    assert_int_equal(sulfur_cache_invalidate(cache,f.class_id,"bytes"),OK);
    assert_int_equal(stats(cache).stale_entries,4);
    assert_ptr_equal(sulfur_cache_entry_object(bundle),old_bundle);
    assert_ptr_equal(sulfur_cache_entry_object(bytes),old_bytes);
    assert_int_equal(sulfur_cache_entry_version(bytes),old_bytes_version);
    sulfur_cache_retain(bytes);
    assert_ptr_equal(sulfur_cache_entry_object(bytes),old_bytes);
    sulfur_cache_release(bytes);
    assert_int_equal(f.destroyed,0);

    sulfur_cache_entry *fresh = acquire(cache,&f,"bundle");
    sulfur_cache_entry *fresh_texture = acquire(cache,&f,"texture");
    sulfur_cache_entry *same_unrelated = acquire(cache,&f,"unrelated");
    assert_ptr_not_equal(bundle,fresh);
    assert_ptr_equal(unrelated,same_unrelated);
    assert_true(sulfur_cache_entry_version(fresh) > old_bundle_version);
    assert_true(sulfur_cache_entry_version(fresh_texture) > old_texture_version);
    assert_int_equal(f.loads,9);
    assert_int_equal(stats(cache).retained_bytes,36);
    sulfur_cache_release(bundle);
    assert_int_equal(f.destroyed,4);
    assert_string_equal(f.order[0],"bundle");
    assert_string_equal(f.order[1],"texture");
    assert_string_equal(f.order[2],"image");
    assert_string_equal(f.order[3],"bytes");
    sulfur_cache_release(fresh);
    sulfur_cache_release(fresh_texture);
    sulfur_cache_release(same_unrelated);
    sulfur_cache_release(unrelated);
    assert_int_equal(sulfur_cache_destroy(cache),OK);
    assert_int_equal(f.destroyed,9);
}

static void test_deferred_destruction(void **state)
{
    (void)state;
    struct fixture f = {.busy_key = "texture"};
    sulfur_cache *cache = create(&f,0);
    sulfur_cache_entry *texture = acquire(cache,&f,"texture");
    assert_int_equal(sulfur_cache_invalidate(cache,f.class_id,"image"),OK);
    sulfur_cache_release(texture);
    assert_int_equal(f.attempts,1);
    assert_int_equal(f.destroyed,0);
    assert_int_equal(stats(cache).pending_entries,1);
    assert_int_equal(stats(cache).stale_entries,1);
    assert_int_equal(stats(cache).retained_bytes,12);
    assert_int_equal(sulfur_cache_collect(cache),BUSY);
    assert_int_equal(f.attempts,2);

    sulfur_cache_entry *fresh = acquire(cache,&f,"texture");
    assert_int_equal(f.loads,5);
    assert_int_equal(f.attempts,2);
    assert_int_equal(sulfur_cache_destroy(cache),BUSY);
    assert_int_equal(f.attempts,2);
    sulfur_cache_release(fresh);
    assert_int_equal(sulfur_cache_destroy(cache),BUSY);
    assert_int_equal(f.attempts,4);
    assert_int_equal(stats(cache).pending_entries,2);
    assert_int_equal(stats(cache).retained_bytes,20);
    assert_int_equal(sulfur_cache_acquire(cache,f.class_id,"other",&fresh),BUSY);
    assert_null(fresh);

    f.busy_key = NULL;
    assert_int_equal(sulfur_cache_collect(cache),OK);
    assert_int_equal(f.destroyed,5);
    assert_string_equal(f.order[0],"texture");
    assert_string_equal(f.order[1],"texture");
    assert_string_equal(f.order[2],"image");
    assert_string_equal(f.order[3],"image");
    assert_string_equal(f.order[4],"bytes");
    assert_int_equal(stats(cache).entry_count,0);
    assert_int_equal(sulfur_cache_destroy(cache),OK);
}

static void test_budget_and_idle_order(void **state)
{
    (void)state;
    struct fixture f = {0};
    sulfur_cache *cache = create(&f,8);
    sulfur_cache_release(acquire(cache,&f,"first"));
    sulfur_cache_release(acquire(cache,&f,"second"));
    sulfur_cache_release(acquire(cache,&f,"first"));
    sulfur_cache_entry *third = acquire(cache,&f,"third");
    assert_int_equal(f.loads,3);
    assert_int_equal(f.destroyed,1);
    assert_string_equal(f.order[0],"second");
    assert_int_equal(stats(cache).idle_entries,1);
    assert_false(stats(cache).over_budget);

    sulfur_cache_release(third);
    sulfur_cache_entry *texture = acquire(cache,&f,"texture");
    assert_int_equal(f.destroyed,3);
    assert_true(stats(cache).over_budget);
    assert_int_equal(stats(cache).retained_bytes,12);
    assert_int_equal(stats(cache).idle_entries,0);
    assert_int_equal(sulfur_cache_collect(cache),OK);
    sulfur_cache_release(texture);
    assert_false(stats(cache).over_budget);
    assert_int_equal(stats(cache).retained_bytes,8);
    assert_string_equal(f.order[3],"texture");
    assert_int_equal(sulfur_cache_destroy(cache),OK);
    assert_string_equal(f.order[4],"image");
    assert_string_equal(f.order[5],"bytes");
}

static void test_errors_and_accounting(void **state)
{
    (void)state;
    struct fixture f = {.busy_key = "partial", .huge = true};
    sulfur_cache *cache = create(&f,SIZE_MAX);
    sulfur_cache_entry *entry;
    assert_int_equal(sulfur_cache_acquire(cache,f.class_id,"recursive-a",&entry),INVALID);
    assert_null(entry);
    assert_int_equal(stats(cache).entry_count,0);
    assert_int_equal(sulfur_cache_acquire(cache,f.class_id,"empty-result",&entry),INVALID);
    assert_int_equal(sulfur_cache_acquire(cache,f.class_id,"partial",&entry),SULFUR_STATUS_TRANSFER_FAILED);
    assert_null(entry);
    assert_int_equal(stats(cache).retained_bytes,SIZE_MAX);
    assert_true(stats(cache).over_budget);
    assert_int_equal(stats(cache).pending_entries,1);
    assert_int_equal(f.attempts,1);
    assert_int_equal(f.destroyed,0);

    f.destroy_failure = SULFUR_STATUS_DEVICE_LOST;
    assert_int_equal(sulfur_cache_collect(cache),SULFUR_STATUS_DEVICE_LOST);
    assert_int_equal(stats(cache).pending_entries,1);
    assert_int_equal(sulfur_cache_destroy(cache),BUSY);
    f.busy_key = NULL;
    assert_int_equal(sulfur_cache_collect(cache),OK);
    assert_int_equal(stats(cache).entry_count,0);
    assert_false(stats(cache).over_budget);
    assert_int_equal(stats(cache).retained_bytes,0);
    assert_int_equal(sulfur_cache_destroy(cache),OK);
    assert_int_equal(f.destroyed,3);
}

static void test_long_graph(void **state)
{
    (void)state;
    enum { COUNT = 2048 };
    struct fixture f = {0};
    sulfur_cache *cache = create(&f,0);
    sulfur_cache_entry *first = acquire(cache,&f,"item-0"), *last = first;
    for (unsigned i = 1; i < COUNT; ++i) {
        char key[24];
        snprintf(key,sizeof(key),"item-%u",i);
        sulfur_cache_entry *next = acquire(cache,&f,key);
        assert_int_equal(sulfur_cache_add_dependency(next,last),OK);
        if (last != first) {
            sulfur_cache_release(last);
        }
        last = next;
    }
    assert_int_equal(sulfur_cache_add_dependency(first,last),INVALID);
    sulfur_cache_release(first);
    assert_int_equal(sulfur_cache_invalidate(cache,f.class_id,"item-0"),OK);
    assert_int_equal(stats(cache).stale_entries,COUNT);
    assert_int_equal(f.destroyed,0);
    sulfur_cache_release(last);
    assert_int_equal(f.destroyed,COUNT);
    assert_int_equal(stats(cache).entry_count,0);
    assert_int_equal(sulfur_cache_destroy(cache),OK);
}

#ifdef __linux__
static void test_allocation_failures(void **state)
{
    (void)state;
    struct fixture f = {0};
    sulfur_cache *cache;
    allocations_until_failure = 0;
    assert_int_equal(sulfur_cache_create(NULL,&cache),OOM);
    assert_null(cache);
    assert_int_equal(sulfur_cache_create(NULL,&cache),OK);
    const sulfur_cache_class cls = {.name = "fixture", .load = load_object, .destroy = destroy_object, .user = &f};
    for (size_t i = 0; i < 2; ++i) {
        allocations_until_failure = i;
        assert_int_equal(sulfur_cache_register_class(cache,&cls,&f.class_id),OOM);
        assert_int_equal(stats(cache).class_count,0);
    }
    assert_int_equal(sulfur_cache_register_class(cache,&cls,&f.class_id),OK);

    sulfur_cache_entry *entry;
    allocations_until_failure = 0;
    assert_int_equal(sulfur_cache_acquire(cache,f.class_id,"a",&entry),OOM);
    allocations_until_failure = 1;
    assert_int_equal(sulfur_cache_acquire(cache,f.class_id,"a",&entry),OOM);
    allocations_until_failure = 1;
    assert_int_equal(sulfur_cache_acquire(cache,f.class_id,"a",&entry),OOM);
    assert_null(entry);
    assert_int_equal(stats(cache).entry_count,0);
    entry = acquire(cache,&f,"a");
    sulfur_cache_entry *dependency = acquire(cache,&f,"b");
    allocations_until_failure = 0;
    assert_int_equal(sulfur_cache_add_dependency(entry,dependency),OOM);
    assert_int_equal(sulfur_cache_add_dependency(entry,dependency),OK);
    sulfur_cache_release(dependency);
    sulfur_cache_release(entry);
    assert_int_equal(sulfur_cache_destroy(cache),OK);
    assert_int_equal(f.destroyed,2);
}
#endif

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_references_keys_and_classes),
        cmocka_unit_test(test_transitive_invalidation),
        cmocka_unit_test(test_deferred_destruction),
        cmocka_unit_test(test_budget_and_idle_order),
        cmocka_unit_test(test_errors_and_accounting),
        cmocka_unit_test(test_long_graph),
#ifdef __linux__
        cmocka_unit_test(test_allocation_failures),
#endif
    };
    return cmocka_run_group_tests(tests,NULL,NULL);
}
