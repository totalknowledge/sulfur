#ifndef _WIN32
#define _GNU_SOURCE
#endif

#include <sulfur/embed/java.h>

#include "embed_internal.h"
#include "adapter_internal.h"
#include "src/embed/java_bridge.h"

#include <jni.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dirent.h>
#include <dlfcn.h>
#include <sys/stat.h>
#endif
#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


typedef struct java_binding {
    struct java_binding *next;
    sulfur_embed_native_function call;
    void *user;
    char name[];
} java_binding;

typedef struct java_state {
    sulfur_embed_context *context;
    JavaVM *vm;
    JNIEnv *jni;
    jclass bridge, object_class, array_class, bytes_class, bool_class, int_class, real_class, text_class;
    jclass function_class, unsigned_class, map_class, typed_buffer, budget_exception;
    jmethodID create_loader, load, invoke, decode, encode, normalize;
    jmethodID apply, new_unsigned, unsigned_value, create_map, map_entries, map_put, create_buffer, buffer_encoded;
    jmethodID bool_value, int_value, real_value, new_bool, new_int, new_real;
    jobject loader;
    java_binding *bindings;
    bool keep_thread_attached;
} java_state;

typedef struct java_reference {
    JavaVM *vm;
    jobject object;
} java_reference;

static once_flag jvm_once = ONCE_FLAG_INIT;
static mtx_t jvm_lock;
static bool jvm_lock_ready;
static JavaVM *process_vm;
static jclass process_bridge;
static bool bridge_registered;
static thread_local java_state *active_state;
const char sulfur_embed_java_worker_thread = 0;

static void initialize_jvm_lock(void)
{
    jvm_lock_ready = mtx_init(&jvm_lock, mtx_plain) == thrd_success;
}

static JNIEnv *attach_java(JavaVM *vm, bool *attached)
{
    JNIEnv *jni = NULL;
    *attached = false;
    const jint status = (*vm)->GetEnv(vm, (void **)&jni, JNI_VERSION_1_8);
    if (status == JNI_EDETACHED) {
        *attached = (*vm)->AttachCurrentThreadAsDaemon(vm, (void **)&jni, NULL) == JNI_OK;
        return *attached ? jni : NULL;
    }
    return status == JNI_OK ? jni : NULL;
}

static void release_reference(void *user)
{
    java_reference *reference = user;
    bool attached;
    JNIEnv *jni = attach_java(reference->vm, &attached);
    if (jni != NULL) (*jni)->DeleteGlobalRef(jni, reference->object);
    if (attached) (*reference->vm)->DetachCurrentThread(reference->vm);
    free(reference);
}

static sulfur_status retain_callback(java_state *state, jobject object, sulfur_embed_value *out)
{
    java_reference *reference = malloc(sizeof(*reference));
    if (reference == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    JNIEnv *jni = state->jni;
    reference->vm = state->vm;
    reference->object = (*jni)->NewGlobalRef(jni, object);
    if (reference->object == NULL) {
        free(reference);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_status status = sulfur_embed_value_runtime_object(state->context, SULFUR_EMBED_CALLABLE,
        reference, release_reference, reference, out);
    if (status != SULFUR_STATUS_SUCCESS) release_reference(reference);
    return status;
}

static sulfur_status create(sulfur_embed_context *context, const sulfur_embed_configuration *config, void **state,
    sulfur_embed_diagnostic *diagnostic)
{
    (void)diagnostic;
    java_state *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->context = context;
    created->keep_thread_attached = config->adapter_config == &sulfur_embed_java_worker_thread;
    *state = created;
    return SULFUR_STATUS_SUCCESS;
}

static jbyteArray to_bytes(JNIEnv *jni, const void *bytes, size_t size)
{
    if (size > INT32_MAX || (bytes == NULL && size != 0)) {
        return NULL;
    }
    jbyteArray array = (*jni)->NewByteArray(jni, (jsize)size);
    if (array != NULL && size != 0) {
        (*jni)->SetByteArrayRegion(jni, array, 0, (jsize)size, bytes);
    }
    return array;
}

static jstring to_string(java_state *state, const char *text, size_t size)
{
    JNIEnv *jni = state->jni;
    jbyteArray bytes = to_bytes(jni, text, size);
    jstring string = bytes == NULL ? NULL : (*jni)->CallStaticObjectMethod(jni, state->bridge, state->decode, bytes);
    (*jni)->DeleteLocalRef(jni, bytes);
    return string;
}

static sulfur_status from_bytes(JNIEnv *jni, jbyteArray bytes, bool text, sulfur_embed_value_budget *budget,
    sulfur_embed_value *value)
{
    if (bytes == NULL) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    const jsize count = (*jni)->GetArrayLength(jni, bytes);
    if (count < 0) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (budget != NULL) {
        const sulfur_status charged = sulfur_embed_value_budget_bytes(budget, (size_t)count + (text ? 1U : 0U));
        if (charged != SULFUR_STATUS_SUCCESS) {
            return charged;
        }
    }
    unsigned char *copy = malloc((size_t)count + 1);
    if (copy == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    (*jni)->GetByteArrayRegion(jni, bytes, 0, count, (jbyte *)copy);
    copy[count] = 0;
    sulfur_embed_value borrowed = {.kind = text ? SULFUR_EMBED_STRING : SULFUR_EMBED_BYTES};
    if (text) {
        borrowed.as.string.data = (const char *)copy;
        borrowed.as.string.size = (size_t)count;
    } else {
        borrowed.as.bytes.data = copy;
        borrowed.as.bytes.size = (size_t)count;
    }
    const sulfur_status status = sulfur_embed_value_own(&borrowed, free, copy);
    if (status == SULFUR_STATUS_SUCCESS) {
        *value = borrowed;
    } else {
        free(copy);
    }
    return status;
}

static sulfur_status from_string(java_state *state, jstring text, sulfur_embed_value_budget *budget,
    sulfur_embed_value *value)
{
    JNIEnv *jni = state->jni;
    jbyteArray bytes = (*jni)->CallStaticObjectMethod(jni, state->bridge, state->encode, text);
    const sulfur_status status = from_bytes(jni, bytes, true, budget, value);
    (*jni)->DeleteLocalRef(jni, bytes);
    return status;
}

typedef struct java_out_frame {
    const sulfur_embed_value *value;
    jobject object;
    size_t index;
} java_out_frame;

static size_t collection_count(const sulfur_embed_value *value)
{
    return value->kind == SULFUR_EMBED_ARRAY ? value->as.array.count :
        value->kind == SULFUR_EMBED_MAP ? value->as.map.count : 0;
}

static sulfur_status charge_java(const sulfur_embed_value *value, size_t depth, sulfur_embed_value_budget *budget)
{
    const size_t bytes = value->kind == SULFUR_EMBED_STRING ? value->as.string.size :
        value->kind == SULFUR_EMBED_BYTES ? value->as.bytes.size : 0;
    return sulfur_embed_value_budget_charge(budget, depth, collection_count(value), bytes);
}

static sulfur_status to_java_value(java_state *state, const sulfur_embed_value *value, jobject *out);

/* Converts one value tree with an explicit stack, so nesting allowed by the budget does not consume the C stack.
 * Collections are created empty and filled as the walk reaches their items; each open collection holds one local
 * reference. */
static sulfur_status to_java(java_state *state, const sulfur_embed_value *value, size_t depth,
    sulfur_embed_value_budget *budget, jobject *out)
{
    sulfur_status status = charge_java(value, depth, budget);
    jobject root = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = to_java_value(state, value, &root);
    }
    if (status != SULFUR_STATUS_SUCCESS || collection_count(value) == 0) {
        *out = root;
        return status;
    }
    JNIEnv *jni = state->jni;
    java_out_frame inline_frames[16];
    java_out_frame *frames = inline_frames;
    size_t capacity = sizeof(inline_frames) / sizeof(*inline_frames), count = 1;
    frames[0] = (java_out_frame){value, root, 0};
    while (count != 0 && status == SULFUR_STATUS_SUCCESS) {
        java_out_frame *frame = &frames[count - 1];
        const bool array = frame->value->kind == SULFUR_EMBED_ARRAY;
        if (frame->index == collection_count(frame->value)) {
            if (count > 1) {
                (*jni)->DeleteLocalRef(jni, frame->object);
            }
            --count;
            continue;
        }
        const size_t index = frame->index++;
        const sulfur_embed_pair *pair = array ? NULL : &frame->value->as.map.items[index];
        const sulfur_embed_value *child = array ? &frame->value->as.array.items[index] : &pair->value;
        jobject item = NULL;
        status = charge_java(child, depth + count, budget);
        if (status == SULFUR_STATUS_SUCCESS && (*jni)->EnsureLocalCapacity(jni, 4) != JNI_OK) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = to_java_value(state, child, &item);
        }
        if (status == SULFUR_STATUS_SUCCESS && array) {
            (*jni)->SetObjectArrayElement(jni, frame->object, (jsize)index, item);
        } else if (status == SULFUR_STATUS_SUCCESS) {
            jstring key = to_string(state, pair->key, pair->key_size);
            if (key == NULL) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
            } else {
                jobject previous = (*jni)->CallObjectMethod(jni, frame->object, state->map_put, key, item);
                (*jni)->DeleteLocalRef(jni, previous);
                (*jni)->DeleteLocalRef(jni, key);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && (*jni)->ExceptionCheck(jni)) {
            status = SULFUR_STATUS_INVALID_PROGRAM;
        }
        if (status != SULFUR_STATUS_SUCCESS || collection_count(child) == 0) {
            (*jni)->DeleteLocalRef(jni, item);
            continue;
        }
        if (count == capacity && !sulfur_embed_value_frames_grow((void **)&frames, &capacity, sizeof(*frames),
            inline_frames)) {
            (*jni)->DeleteLocalRef(jni, item);
            status = SULFUR_STATUS_ALLOCATION_FAILED;
            continue;
        }
        frames[count++] = (java_out_frame){child, item, 0};
    }
    while (count > 1) {
        (*jni)->DeleteLocalRef(jni, frames[--count].object);
    }
    if (frames != inline_frames) {
        free(frames);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        (*jni)->DeleteLocalRef(jni, root);
        root = NULL;
    }
    *out = root;
    return status;
}

/* Converts a scalar, or creates the empty Java array or map for a collection. */
static sulfur_status to_java_value(java_state *state, const sulfur_embed_value *value, jobject *out)
{
    JNIEnv *jni = state->jni;
    jobject object = NULL;
    switch (value->kind) {
    case SULFUR_EMBED_NULL:
        *out = NULL;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_EMBED_BOOL:
        object = (*jni)->CallStaticObjectMethod(jni, state->bool_class, state->new_bool, (jboolean)value->as.boolean);
        break;
    case SULFUR_EMBED_I64:
    case SULFUR_EMBED_U64: {
        int64_t integer;
        if (sulfur_embed_value_to_i64(value, &integer) != SULFUR_STATUS_SUCCESS) {
            jlong bits;
            static_assert(sizeof(bits) == sizeof(value->as.u64));
            memcpy(&bits, &value->as.u64, sizeof(bits));
            object = (*jni)->CallStaticObjectMethod(jni, state->bridge, state->new_unsigned, bits);
            break;
        }
        object = (*jni)->CallStaticObjectMethod(jni, state->int_class, state->new_int, (jlong)integer);
        break;
    }
    case SULFUR_EMBED_F64:
        object = (*jni)->CallStaticObjectMethod(jni, state->real_class, state->new_real, (jdouble)value->as.f64);
        break;
    case SULFUR_EMBED_STRING:
        object = to_string(state, value->as.string.data, value->as.string.size);
        break;
    case SULFUR_EMBED_BYTES:
        object = to_bytes(jni, value->as.bytes.data, value->as.bytes.size);
        break;
    case SULFUR_EMBED_BUFFER: {
        size_t size;
        sulfur_status status = sulfur_embed_value_encode_with_limits(value, &state->context->value_limits,
            NULL, 0, &size);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (size > INT32_MAX) return SULFUR_STATUS_INVALID_RANGE;
        void *bytes = malloc(size);
        if (bytes == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        status = sulfur_embed_value_encode_with_limits(value, &state->context->value_limits, bytes, size, &size);
        jbyteArray data = status == SULFUR_STATUS_SUCCESS ? to_bytes(jni, bytes, size) : NULL;
        free(bytes);
        if (data == NULL) return status == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_INVALID_PROGRAM : status;
        object = (*jni)->NewObject(jni, state->typed_buffer, state->create_buffer, data);
        (*jni)->DeleteLocalRef(jni, data);
        break;
    }
    case SULFUR_EMBED_CALLABLE: {
        const java_reference *reference = sulfur_embed_value_owner_data(value, state->context, release_reference);
        if (reference == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
        object = (*jni)->NewLocalRef(jni, reference->object);
        break;
    }
    case SULFUR_EMBED_ARRAY: {
        const size_t count = value->as.array.count;
        if (count != 0 && value->as.array.items == NULL) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (count > INT32_MAX) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        object = (*jni)->NewObjectArray(jni, (jsize)count, state->object_class, NULL);
        if (object == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        break;
    }
    case SULFUR_EMBED_MAP: {
        const size_t count = value->as.map.count;
        if (count != 0 && value->as.map.items == NULL) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        object = (*jni)->CallStaticObjectMethod(jni, state->bridge, state->create_map);
        if (object == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        break;
    }
    default:
        return SULFUR_STATUS_UNSUPPORTED;
    }
    *out = object;
    return object != NULL ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_PROGRAM;
}

static sulfur_status from_java(java_state *state, jobject raw, size_t depth, sulfur_embed_value_budget *budget,
    sulfur_embed_value *value);

static jint budget_count(const sulfur_embed_value_budget *budget)
{
    const size_t available = budget->limits.max_nodes - budget->nodes;
    return (jint)(available < INT32_MAX / 2 ? available : INT32_MAX / 2);
}

/* Argument lists travel as one Java array. The wrapper is not a script value, so it receives its own node and level,
 * matching the other adapters, which charge each argument at the root. */
static sulfur_embed_value_budget argument_budget(const java_state *state)
{
    sulfur_embed_value_budget budget = {.limits = state->context->value_limits};
    if (budget.limits.max_nodes < SIZE_MAX) {
        ++budget.limits.max_nodes;
    }
    if (budget.limits.max_depth < SIZE_MAX) {
        ++budget.limits.max_depth;
    }
    return budget;
}

static sulfur_status bridge_failure(java_state *state)
{
    JNIEnv *jni = state->jni;
    jthrowable exception = (*jni)->ExceptionOccurred(jni);
    if (exception == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const bool budget = (*jni)->IsInstanceOf(jni, exception, state->budget_exception);
    (*jni)->DeleteLocalRef(jni, exception);
    if (!budget) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    (*jni)->ExceptionClear(jni);
    return SULFUR_STATUS_INVALID_RANGE;
}

typedef struct java_in_frame {
    jobjectArray container;
    sulfur_embed_value *items, *keys, *result;
    sulfur_embed_pair *pairs;
    jsize count, index;
    bool map, open;
} java_in_frame;

static void close_import(java_state *state, java_in_frame *frame)
{
    for (jsize i = 0; i < frame->index; ++i) {
        if (frame->map) {
            sulfur_embed_value_release(&frame->keys[i]);
            sulfur_embed_value_release(&frame->pairs[i].value);
        } else {
            sulfur_embed_value_release(&frame->items[i]);
        }
    }
    free(frame->items);
    free(frame->keys);
    free(frame->pairs);
    (*state->jni)->DeleteLocalRef(state->jni, frame->container);
    frame->open = false;
}

/* Opens an Object[] of items, or of alternating keys and values for a map, taking its local reference. */
static sulfur_status open_import(java_state *state, jobjectArray container, bool map, sulfur_embed_value *result,
    sulfur_embed_value_budget *budget, java_in_frame *frame)
{
    JNIEnv *jni = state->jni;
    const jsize length = (*jni)->GetArrayLength(jni, container);
    const jsize count = map ? length / 2 : length;
    sulfur_status status = length < 0 ? SULFUR_STATUS_INVALID_PROGRAM : sulfur_embed_value_budget_items(budget,
        (size_t)count, map ? sizeof(sulfur_embed_pair) : sizeof(sulfur_embed_value));
    if (status != SULFUR_STATUS_SUCCESS) {
        (*jni)->DeleteLocalRef(jni, container);
        return status;
    }
    *frame = (java_in_frame){.container = container, .result = result, .count = count, .map = map, .open = true};
    const size_t slots = count != 0 ? (size_t)count : 1;
    if (map) {
        frame->pairs = calloc(slots, sizeof(*frame->pairs));
        frame->keys = calloc(slots, sizeof(*frame->keys));
    } else {
        frame->items = calloc(slots, sizeof(*frame->items));
    }
    if (map ? frame->pairs == NULL || frame->keys == NULL : frame->items == NULL) {
        close_import(state, frame);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status from_java_value(java_state *state, jobject raw, size_t depth, sulfur_embed_value_budget *budget,
    sulfur_embed_value *value, java_in_frame *frame);

/* Converts a Java object tree with an explicit stack of open collections. Each collection is copied into its owned
 * value once all of its items are converted. */
static sulfur_status from_java(java_state *state, jobject raw, size_t depth, sulfur_embed_value_budget *budget,
    sulfur_embed_value *value)
{
    JNIEnv *jni = state->jni;
    java_in_frame inline_frames[16];
    java_in_frame *frames = inline_frames;
    size_t capacity = sizeof(inline_frames) / sizeof(*inline_frames);
    frames[0].open = false;
    sulfur_status status = from_java_value(state, raw, depth, budget, value, &frames[0]);
    size_t count = status == SULFUR_STATUS_SUCCESS && frames[0].open ? 1 : 0;
    while (count != 0 && status == SULFUR_STATUS_SUCCESS) {
        java_in_frame *frame = &frames[count - 1];
        if (frame->index == frame->count) {
            const sulfur_embed_value borrowed = frame->map
                ? (sulfur_embed_value){.kind = SULFUR_EMBED_MAP, .as.map = {frame->pairs, (size_t)frame->count}}
                : (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY, .as.array = {frame->items, (size_t)frame->count}};
            status = sulfur_embed_value_retain(&borrowed, frame->result);
            close_import(state, frame);
            --count;
            continue;
        }
        const jsize index = frame->index++;
        if ((*jni)->EnsureLocalCapacity(jni, 4) != JNI_OK) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
            break;
        }
        sulfur_embed_value *slot = frame->map ? &frame->pairs[index].value : &frame->items[index];
        if (frame->map) {
            jstring key = (*jni)->GetObjectArrayElement(jni, frame->container, 2 * index);
            status = from_string(state, key, budget, &frame->keys[index]);
            (*jni)->DeleteLocalRef(jni, key);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
            frame->pairs[index].key = frame->keys[index].as.string.data;
            frame->pairs[index].key_size = frame->keys[index].as.string.size;
        }
        if (count == capacity && !sulfur_embed_value_frames_grow((void **)&frames, &capacity, sizeof(*frames),
            inline_frames)) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
            break;
        }
        frame = &frames[count - 1];
        slot = frame->map ? &frame->pairs[index].value : &frame->items[index];
        jobject item = (*jni)->GetObjectArrayElement(jni, frame->container, frame->map ? 2 * index + 1 : index);
        frames[count].open = false;
        status = from_java_value(state, item, depth + count, budget, slot, &frames[count]);
        (*jni)->DeleteLocalRef(jni, item);
        if (status == SULFUR_STATUS_SUCCESS && frames[count].open) {
            ++count;
        }
    }
    while (count != 0) {
        close_import(state, &frames[--count]);
    }
    if (frames != inline_frames) {
        free(frames);
    }
    return status;
}

/* Converts a scalar or opaque object into value, or opens frame for an array or map. */
static sulfur_status from_java_value(java_state *state, jobject raw, size_t depth, sulfur_embed_value_budget *budget,
    sulfur_embed_value *value, java_in_frame *frame)
{
    const sulfur_status charged = sulfur_embed_value_budget_charge(budget, depth, 0, 0);
    if (charged != SULFUR_STATUS_SUCCESS) {
        return charged;
    }
    if (raw == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    JNIEnv *jni = state->jni;
    jobject object = (*jni)->CallStaticObjectMethod(jni, state->bridge, state->normalize, raw, budget_count(budget));
    if (object == NULL) {
        return bridge_failure(state);
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if ((*jni)->IsInstanceOf(jni, object, state->bool_class)) {
        *value = (sulfur_embed_value){.kind = SULFUR_EMBED_BOOL,
            .as.boolean = (*jni)->CallBooleanMethod(jni, object, state->bool_value) != JNI_FALSE};
    } else if ((*jni)->IsInstanceOf(jni, object, state->int_class)) {
        *value = (sulfur_embed_value){.kind = SULFUR_EMBED_I64,
            .as.i64 = (*jni)->CallLongMethod(jni, object, state->int_value)};
    } else if ((*jni)->IsInstanceOf(jni, object, state->unsigned_class)) {
        *value = (sulfur_embed_value){.kind = SULFUR_EMBED_U64,
            .as.u64 = (uint64_t)(*jni)->CallLongMethod(jni, object, state->unsigned_value)};
    } else if ((*jni)->IsInstanceOf(jni, object, state->real_class)) {
        *value = (sulfur_embed_value){.kind = SULFUR_EMBED_F64,
            .as.f64 = (*jni)->CallDoubleMethod(jni, object, state->real_value)};
    } else if ((*jni)->IsInstanceOf(jni, object, state->text_class)) {
        status = from_string(state, object, budget, value);
    } else if ((*jni)->IsInstanceOf(jni, object, state->bytes_class)) {
        status = from_bytes(jni, object, false, budget, value);
    } else if ((*jni)->IsInstanceOf(jni, object, state->typed_buffer)) {
        jbyteArray data = (*jni)->CallObjectMethod(jni, object, state->buffer_encoded);
        sulfur_embed_value encoded = {0};
        status = from_bytes(jni, data, false, NULL, &encoded);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_embed_value_decode_with_limits(encoded.as.bytes.data, encoded.as.bytes.size,
                &state->context->value_limits, value);
        }
        if (status == SULFUR_STATUS_SUCCESS && value->kind == SULFUR_EMBED_BUFFER) {
            status = sulfur_embed_value_budget_bytes(budget, value->as.buffer.size);
            if (status != SULFUR_STATUS_SUCCESS) {
                sulfur_embed_value_release(value);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && value->kind != SULFUR_EMBED_BUFFER) {
            sulfur_embed_value_release(value);
            status = SULFUR_STATUS_INVALID_PROGRAM;
        }
        sulfur_embed_value_release(&encoded);
        (*jni)->DeleteLocalRef(jni, data);
    } else if ((*jni)->IsInstanceOf(jni, object, state->array_class)) {
        status = open_import(state, object, false, value, budget, frame);
        object = NULL;
    } else if ((*jni)->IsInstanceOf(jni, object, state->map_class)) {
        jobjectArray entries = (*jni)->CallStaticObjectMethod(jni, state->bridge, state->map_entries, object,
            budget_count(budget));
        if (entries == NULL) {
            status = bridge_failure(state);
            status = status == SULFUR_STATUS_UNSUPPORTED ? SULFUR_STATUS_INVALID_PROGRAM : status;
        } else {
            status = open_import(state, entries, true, value, budget, frame);
        }
    } else if ((*jni)->IsInstanceOf(jni, object, state->function_class)) {
        status = retain_callback(state, object, value);
    } else {
        status = SULFUR_STATUS_UNSUPPORTED;
    }
    (*jni)->DeleteLocalRef(jni, object);
    return status;
}

static jobject JNICALL invoke_binding(JNIEnv *jni, jclass bridge, jstring name, jobjectArray args)
{
    (void)bridge;
    java_state *state = active_state;
    sulfur_embed_value key = {0}, arguments = {0}, result = {0};
    sulfur_status status = state != NULL && name != NULL && args != NULL ?
        from_string(state, name, NULL, &key) : SULFUR_STATUS_INVALID_ARGUMENT;
    const java_binding *binding = status == SULFUR_STATUS_SUCCESS ? state->bindings : NULL;
    if (binding != NULL && memchr(key.as.string.data, '\0', key.as.string.size) != NULL) {
        binding = NULL;
    }
    while (binding != NULL && strcmp(binding->name, key.as.string.data) != 0) {
        binding = binding->next;
    }
    jobject returned = NULL;
    if (binding != NULL) {
        sulfur_embed_value_budget budget = argument_budget(state);
        status = from_java(state, args, 0, &budget, &arguments);
        if (status == SULFUR_STATUS_SUCCESS && arguments.kind != SULFUR_EMBED_ARRAY) {
            status = SULFUR_STATUS_INVALID_PROGRAM;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_embed_diagnostic diagnostic = {0};
            status = binding->call(state->context, NULL, arguments.as.array.items, arguments.as.array.count,
                &result, &diagnostic, binding->user);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            budget = (sulfur_embed_value_budget){.limits = state->context->value_limits};
            status = to_java(state, &result, 0, &budget, &returned);
        }
    } else {
        status = SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_embed_value_release(&result);
    sulfur_embed_value_release(&arguments);
    sulfur_embed_value_release(&key);
    if (status != SULFUR_STATUS_SUCCESS && !(*jni)->ExceptionCheck(jni)) {
        jclass exception = (*jni)->FindClass(jni, "java/lang/SecurityException");
        if (exception != NULL) {
            (*jni)->ThrowNew(jni, exception, "Sulfur binding denied or invalid");
            (*jni)->DeleteLocalRef(jni, exception);
        }
    }
    return returned;
}

static jclass retain_class(JNIEnv *jni, const char *name)
{
    jclass local = (*jni)->FindClass(jni, name);
    jclass global = local == NULL ? NULL : (*jni)->NewGlobalRef(jni, local);
    (*jni)->DeleteLocalRef(jni, local);
    return global;
}

static bool initialize_bridge(java_state *state)
{
    JNIEnv *jni = state->jni;
    if (process_bridge == NULL) {
        jclass local = (*jni)->DefineClass(jni, "SulfurJavaBridge", NULL, (const jbyte *)sulfur_java_bridge,
            (jsize)sulfur_java_bridge_len);
        if (local == NULL) return false;
        jclass buffer = (*jni)->DefineClass(jni, "SulfurJavaBridge$TypedBuffer", NULL, (const jbyte *)sulfur_java_typed_buffer,
            (jsize)sulfur_java_typed_buffer_len);
        if (buffer == NULL) {
            (*jni)->DeleteLocalRef(jni, local);
            return false;
        }
        (*jni)->DeleteLocalRef(jni, buffer);
        process_bridge = (*jni)->NewGlobalRef(jni, local);
        (*jni)->DeleteLocalRef(jni, local);
    }
    state->bridge = (*jni)->NewGlobalRef(jni, process_bridge);
    if (state->bridge == NULL) {
        return false;
    }
    if (!bridge_registered) {
        JNINativeMethod native = {.name = "call", .signature = "(Ljava/lang/String;[Ljava/lang/Object;)Ljava/lang/Object;"};
        jobject (JNICALL *function)(JNIEnv *, jclass, jstring, jobjectArray) = invoke_binding;
        static_assert(sizeof(native.fnPtr) == sizeof(function));
        memcpy(&native.fnPtr, &function, sizeof(function));
        if ((*jni)->RegisterNatives(jni, state->bridge, &native, 1) != JNI_OK) return false;
        bridge_registered = true;
    }
    state->object_class = retain_class(jni, "java/lang/Object");
    state->array_class = retain_class(jni, "[Ljava/lang/Object;");
    state->bytes_class = retain_class(jni, "[B");
    state->bool_class = retain_class(jni, "java/lang/Boolean");
    state->int_class = retain_class(jni, "java/lang/Long");
    state->real_class = retain_class(jni, "java/lang/Double");
    state->text_class = retain_class(jni, "java/lang/String");
    state->function_class = retain_class(jni, "java/util/function/Function");
    state->unsigned_class = retain_class(jni, "java/math/BigInteger");
    state->map_class = retain_class(jni, "java/util/Map");
    state->typed_buffer = retain_class(jni, "SulfurJavaBridge$TypedBuffer");
    state->budget_exception = retain_class(jni, "java/lang/IndexOutOfBoundsException");
    if (state->object_class == NULL || state->array_class == NULL || state->bytes_class == NULL ||
        state->bool_class == NULL || state->int_class == NULL || state->real_class == NULL || state->text_class == NULL ||
        state->function_class == NULL || state->unsigned_class == NULL || state->map_class == NULL ||
        state->typed_buffer == NULL || state->budget_exception == NULL) {
        return false;
    }
    state->create_loader = (*jni)->GetMethodID(jni, state->bridge, "<init>", "()V");
    state->load = (*jni)->GetMethodID(jni, state->bridge, "load", "([B)V");
    state->invoke = (*jni)->GetMethodID(jni, state->bridge, "invoke",
        "(Ljava/lang/String;[Ljava/lang/Object;)Ljava/lang/Object;");
    state->decode = (*jni)->GetStaticMethodID(jni, state->bridge, "decode", "([B)Ljava/lang/String;");
    state->encode = (*jni)->GetStaticMethodID(jni, state->bridge, "encode", "(Ljava/lang/String;)[B");
    state->normalize = (*jni)->GetStaticMethodID(jni, state->bridge, "normalize", "(Ljava/lang/Object;I)Ljava/lang/Object;");
    state->create_map = (*jni)->GetStaticMethodID(jni, state->bridge, "createMap", "()Ljava/util/Map;");
    state->map_entries = (*jni)->GetStaticMethodID(jni, state->bridge, "mapEntries", "(Ljava/util/Map;I)[Ljava/lang/Object;");
    state->map_put = (*jni)->GetMethodID(jni, state->map_class, "put",
        "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
    state->create_buffer = (*jni)->GetMethodID(jni, state->typed_buffer, "<init>", "([B)V");
    state->buffer_encoded = (*jni)->GetMethodID(jni, state->typed_buffer, "encoded", "()[B");
    state->apply = (*jni)->GetMethodID(jni, state->function_class, "apply", "(Ljava/lang/Object;)Ljava/lang/Object;");
    state->new_unsigned = (*jni)->GetStaticMethodID(jni, state->bridge, "unsignedLong", "(J)Ljava/math/BigInteger;");
    state->unsigned_value = (*jni)->GetMethodID(jni, state->unsigned_class, "longValue", "()J");
    state->bool_value = (*jni)->GetMethodID(jni, state->bool_class, "booleanValue", "()Z");
    state->int_value = (*jni)->GetMethodID(jni, state->int_class, "longValue", "()J");
    state->real_value = (*jni)->GetMethodID(jni, state->real_class, "doubleValue", "()D");
    state->new_bool = (*jni)->GetStaticMethodID(jni, state->bool_class, "valueOf", "(Z)Ljava/lang/Boolean;");
    state->new_int = (*jni)->GetStaticMethodID(jni, state->int_class, "valueOf", "(J)Ljava/lang/Long;");
    state->new_real = (*jni)->GetStaticMethodID(jni, state->real_class, "valueOf", "(D)Ljava/lang/Double;");
    jmethodID warm = (*jni)->GetStaticMethodID(jni, state->bridge, "warm", "()V");
    if (state->create_loader == NULL || state->load == NULL || state->invoke == NULL || state->decode == NULL ||
        state->encode == NULL || state->normalize == NULL || state->apply == NULL || state->new_unsigned == NULL ||
        state->create_map == NULL || state->map_entries == NULL || state->map_put == NULL ||
        state->create_buffer == NULL || state->buffer_encoded == NULL ||
        state->unsigned_value == NULL || state->bool_value == NULL || state->int_value == NULL ||
        state->real_value == NULL || state->new_bool == NULL || state->new_int == NULL || state->new_real == NULL || warm == NULL) {
        return false;
    }
    (*jni)->CallStaticVoidMethod(jni, state->bridge, warm);
    return !(*jni)->ExceptionCheck(jni);
}

#ifdef _WIN32
static bool java_runtime_image(char path[static MAX_PATH])
{
    LPCSTR address;
    jint (JNICALL *create_vm)(JavaVM **, void **, void *) = JNI_CreateJavaVM;
    static_assert(sizeof(address) == sizeof(create_vm));
    memcpy(&address, &create_vm, sizeof(address));
    HMODULE module = NULL;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, address, &module)) {
        return false;
    }
    const DWORD length = GetModuleFileNameA(module, path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        return false;
    }
    for (DWORD i = 0; i < length; ++i) {
        if (path[i] == '/') {
            path[i] = '\\';
        }
    }
    const char suffix[] = "\\bin\\server\\jvm.dll";
    const size_t suffix_length = sizeof(suffix) - 1;
    if (length < suffix_length || _stricmp(path + length - suffix_length, suffix) != 0) {
        return false;
    }
    const char modules[] = "\\lib\\modules";
    if (length - suffix_length + sizeof(modules) > MAX_PATH) {
        return false;
    }
    memcpy(path + length - suffix_length, modules, sizeof(modules));
    const DWORD attributes = GetFileAttributesA(path);
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}
#else
static bool java_runtime_image(char path[static PATH_MAX], struct stat *image)
{
    void *address;
    jint (JNICALL *create_vm)(JavaVM **, void **, void *) = JNI_CreateJavaVM;
    static_assert(sizeof(address) == sizeof(create_vm));
    memcpy(&address, &create_vm, sizeof(address));
    Dl_info module;
    if (dladdr(address, &module) == 0 || realpath(module.dli_fname, path) == NULL) {
        return false;
    }
    const char suffix[] = "/server/libjvm.so";
    const size_t length = strlen(path);
    if (length < sizeof(suffix) - 1 || strcmp(path + length - sizeof(suffix) + 1, suffix) != 0) {
        return false;
    }
    strcpy(path + length - sizeof(suffix) + 1, "/modules");
    return stat(path, image) == 0 && S_ISREG(image->st_mode);
}
#endif

static jint start_jvm(JNIEnv **jni)
{
    JavaVMOption options[] = {
        {.optionString = "-Xint"}, {.optionString = "-Xshare:off"}, {.optionString = "-Xms16m"},
        {.optionString = "-Xmx128m"}, {.optionString = "-Xss1024k"}, {.optionString = "-XX:+UseSerialGC"},
        {.optionString = "-XX:ActiveProcessorCount=1"}, {.optionString = "-XX:MaxMetaspaceSize=64m"},
        {.optionString = "-XX:ReservedCodeCacheSize=32m"}, {.optionString = "-XX:InitialCodeCacheSize=32m"},
        {.optionString = "-XX:-UseCompressedClassPointers"}, {.optionString = "-XX:-UseCompressedOops"},
        {.optionString = "-XX:+DisableAttachMechanism"}, {.optionString = "-XX:-EnableDynamicAgentLoading"},
        {.optionString = "-XX:-UsePerfData"}, {.optionString = "-XX:-CreateCoredumpOnCrash"},
        {.optionString = "-Djava.class.path="}, {.optionString = "-Djava.library.path="},
        {.optionString = "-Duser.home=/"}, {.optionString = "-Duser.dir=/"}, {.optionString = "-Djava.io.tmpdir=/"},
        {.optionString = "--illegal-native-access=deny"},
    };
    JavaVMInitArgs args = {.version = JNI_VERSION_1_8, .options = options,
        .nOptions = sizeof(options) / sizeof(options[0]), .ignoreUnrecognized = JNI_FALSE};
    return JNI_CreateJavaVM(&process_vm, (void **)jni, &args);
}

static sulfur_status initialize(void *user, sulfur_embed_diagnostic *diagnostic)
{
    java_state *state = user;
#ifdef _WIN32
    char image_path[MAX_PATH];
    if (!java_runtime_image(image_path)) {
        diagnostic->kind = SULFUR_EMBED_ERROR_RUNTIME;
        snprintf(diagnostic->message, sizeof(diagnostic->message),
            "Cannot locate Java 25 runtime modules alongside the loaded jvm.dll");
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
#else
    char image_path[PATH_MAX];
    struct stat image;
    if (!java_runtime_image(image_path, &image)) {
        diagnostic->kind = SULFUR_EMBED_ERROR_RUNTIME;
        snprintf(diagnostic->message, sizeof(diagnostic->message),
            "Cannot locate Java 25 runtime modules alongside the loaded libjvm.so");
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
#endif
    call_once(&jvm_once, initialize_jvm_lock);
    if (!jvm_lock_ready) return SULFUR_STATUS_INITIALIZATION_FAILED;
    mtx_lock(&jvm_lock);
    bool attached = false;
    jint status = JNI_OK;
    if (process_vm == NULL) {
        status = start_jvm(&state->jni);
        attached = status == JNI_OK;
    } else {
        state->jni = attach_java(process_vm, &attached);
    }
    state->vm = process_vm;
    const bool ready = status == JNI_OK && state->jni != NULL && initialize_bridge(state);
    if (!ready) {
        if (state->jni != NULL) {
            (*state->jni)->ExceptionClear(state->jni);
        }
        diagnostic->kind = SULFUR_EMBED_ERROR_RUNTIME;
        diagnostic->native_code = status;
        snprintf(diagnostic->message, sizeof(diagnostic->message), "Could not initialize a compatible Java 25 runtime or JNI bridge");
    }
    if (attached && (!ready || !state->keep_thread_attached)) (*state->vm)->DetachCurrentThread(state->vm);
    state->jni = NULL;
    mtx_unlock(&jvm_lock);
    return ready ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INITIALIZATION_FAILED;
}

static sulfur_status report(java_state *state, sulfur_status status, sulfur_embed_diagnostic *diagnostic)
{
    JNIEnv *jni = state->jni;
    jthrowable thrown = (*jni)->ExceptionOccurred(jni);
    if (thrown == NULL) {
        return status;
    }
    (*jni)->ExceptionClear(jni);
    diagnostic->kind = SULFUR_EMBED_ERROR_RUNTIME;
    jclass object = (*jni)->GetObjectClass(jni, thrown);
    jmethodID describe = object != NULL ? (*jni)->GetMethodID(jni, object, "toString", "()Ljava/lang/String;") : NULL;
    jstring text = describe != NULL ? (*jni)->CallObjectMethod(jni, thrown, describe) : NULL;
    sulfur_embed_value message = {0};
    if (text != NULL && from_string(state, text, NULL, &message) == SULFUR_STATUS_SUCCESS) {
        snprintf(diagnostic->message, sizeof(diagnostic->message), "%s", message.as.string.data);
    } else {
        snprintf(diagnostic->message, sizeof(diagnostic->message), "Java exception");
    }
    sulfur_embed_value_release(&message);
    (*jni)->ExceptionClear(jni);
    return SULFUR_STATUS_INVALID_PROGRAM;
}

static sulfur_status add_bindings(java_state *state, const sulfur_embed_binding *bindings, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        const sulfur_embed_binding *binding = &bindings[i];
        if (binding->kind != SULFUR_EMBED_BIND_FUNCTION) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        char name[256];
        const char *space = binding->space == NULL ? "" : binding->space;
        const int length = snprintf(name, sizeof(name), "%s%s%s", space, *space == 0 ? "" : ".", binding->name);
        if (length < 0 || (size_t)length >= sizeof(name)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        java_binding *entry = malloc(sizeof(*entry) + (size_t)length + 1);
        if (entry == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        *entry = (java_binding){.next = state->bindings, .call = binding->as.function.call,
            .user = binding->as.function.user};
        memcpy(entry->name, name, (size_t)length + 1);
        state->bindings = entry;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status execute_attached(java_state *state, const sulfur_embed_request *request, sulfur_embed_value *result,
    sulfur_embed_diagnostic *diagnostic)
{
    JNIEnv *jni = state->jni;
    if (request->operation == SULFUR_EMBED_REGISTER_BINDINGS) {
        return add_bindings(state, request->as.bind.bindings, request->as.bind.count);
    }
    if ((*jni)->PushLocalFrame(jni, 16) != JNI_OK) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = SULFUR_STATUS_INVALID_ARGUMENT;
    java_state *previous = active_state;
    active_state = state;
    if (request->operation == SULFUR_EMBED_LOAD_ARTIFACT) {
        jbyteArray artifact = to_bytes(jni, request->as.artifact.data, request->as.artifact.size);
        jobject loader = artifact != NULL ? (*jni)->NewObject(jni, state->bridge, state->create_loader) : NULL;
        if (loader != NULL) {
            (*jni)->CallVoidMethod(jni, loader, state->load, artifact);
            if (!(*jni)->ExceptionCheck(jni)) {
                jobject retained = (*jni)->NewGlobalRef(jni, loader);
                if (retained != NULL) {
                    (*jni)->DeleteGlobalRef(jni, state->loader);
                    state->loader = retained;
                    status = SULFUR_STATUS_SUCCESS;
                }
            }
        }
    } else if (request->operation == SULFUR_EMBED_CALL && state->loader != NULL) {
        const sulfur_embed_value arguments = {.kind = SULFUR_EMBED_ARRAY,
            .as.array = {request->as.call.arguments, request->as.call.count}};
        const char *entry = request->as.call.name;
        jstring name = entry != NULL ? to_string(state, entry, strlen(entry)) : NULL;
        const java_reference *callback = request->as.call.callable == NULL ? NULL :
            sulfur_embed_value_owner_data(request->as.call.callable, state->context, release_reference);
        if (name != NULL || callback != NULL) {
            jobject array = NULL;
            sulfur_embed_value_budget budget = argument_budget(state);
            status = to_java(state, &arguments, 0, &budget, &array);
            if (status == SULFUR_STATUS_SUCCESS) {
                jobject returned = callback != NULL ? (*jni)->CallObjectMethod(jni, callback->object, state->apply, array) :
                    (*jni)->CallObjectMethod(jni, state->loader, state->invoke, name, array);
                if (!(*jni)->ExceptionCheck(jni)) {
                    budget = (sulfur_embed_value_budget){.limits = state->context->value_limits};
                    status = from_java(state, returned, 0, &budget, result);
                }
            }
        }
    }
    status = report(state, status, diagnostic);
    active_state = previous;
    (*jni)->PopLocalFrame(jni, NULL);
    return status;
}

static sulfur_status execute(void *user, const sulfur_embed_request *request, sulfur_embed_value *result,
    sulfur_embed_diagnostic *diagnostic)
{
    java_state *state = user;
    bool attached;
    JNIEnv *jni = attach_java(state->vm, &attached);
    if (jni == NULL) return SULFUR_STATUS_INITIALIZATION_FAILED;
    JNIEnv *previous = state->jni;
    state->jni = jni;
    const sulfur_status status = execute_attached(state, request, result, diagnostic);
    state->jni = previous;
    if (attached) (*state->vm)->DetachCurrentThread(state->vm);
    return status;
}

static void destroy(void *user)
{
    java_state *state = user;
    bool attached = false;
    JNIEnv *jni = state->vm == NULL ? NULL : attach_java(state->vm, &attached);
    if (jni != NULL) {
        const jobject references[] = {state->loader, state->bridge, state->object_class, state->array_class,
            state->bytes_class, state->bool_class, state->int_class, state->real_class, state->text_class,
            state->function_class, state->unsigned_class, state->map_class, state->typed_buffer,
            state->budget_exception};
        for (size_t i = 0; i < sizeof(references) / sizeof(references[0]); ++i) {
            (*jni)->DeleteGlobalRef(jni, references[i]);
        }
        if (attached) (*state->vm)->DetachCurrentThread(state->vm);
    }
    while (state->bindings != NULL) {
        java_binding *entry = state->bindings;
        state->bindings = entry->next;
        free(entry);
    }
    free(state);
}

static sulfur_status acquire_thread(void *user)
{
    (void)user;
    return SULFUR_STATUS_SUCCESS;
}

static const sulfur_embed_adapter adapter = {
    .abi_version = SULFUR_EMBED_ABI_VERSION, .struct_size = sizeof(adapter), .name = "java", .version = "25.0.5.1+2",
    .capabilities = SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_LOAD_ARTIFACT) | SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_CALL) |
        SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_REGISTER_BINDINGS) | SULFUR_EMBED_MULTIPLE_CONTEXTS |
        SULFUR_EMBED_CONCURRENT_CONTEXTS | SULFUR_EMBED_THREAD_HANDOFF | SULFUR_EMBED_REENTRANT |
        SULFUR_EMBED_TYPED_ARRAYS | SULFUR_EMBED_TYPED_MAPS | SULFUR_EMBED_TYPED_BUFFERS |
        SULFUR_EMBED_TYPED_OPTIONALS | SULFUR_EMBED_TYPED_CALLABLES,
    .create = create, .initialize = initialize, .destroy = destroy, .execute = execute,
    .acquire_thread = acquire_thread,
};

const sulfur_embed_adapter *sulfur_embed_java_adapter(void)
{
    return &adapter;
}

int sulfur_embed_java_runtime_image_fd(void)
{
#ifdef _WIN32
    return -1;
#else
    char path[PATH_MAX];
    struct stat expected;
    if (!java_runtime_image(path, &expected)) {
        return -1;
    }
    DIR *files = opendir("/proc/self/fd");
    if (files == NULL) {
        return -1;
    }
    int found = -1;
    for (struct dirent *entry = readdir(files); entry != NULL; entry = readdir(files)) {
        char *end;
        const long fd = strtol(entry->d_name, &end, 10);
        struct stat opened;
        if (*end == '\0' && fd >= 0 && fd <= INT_MAX && fstat((int)fd, &opened) == 0 &&
            opened.st_dev == expected.st_dev && opened.st_ino == expected.st_ino) {
            found = (int)fd;
            break;
        }
    }
    closedir(files);
    return found;
#endif
}
