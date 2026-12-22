#include <sulfur/embed/binding.h>
#include <sulfur/embed/javascript.h>

#include "../adapter_internal.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wpedantic"
#include <cutils.h>
#include <quickjs.h>
#pragma GCC diagnostic pop

#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>

static once_flag class_once = ONCE_FLAG_INIT;
static JSClassID capsule_class;

static bool valid_utf8(const char *text, size_t size)
{
    if (size == 0) return true;
    if (text == NULL) return false;
    const uint8_t *cursor = (const uint8_t *)text;
    const uint8_t *end = cursor + size;
    while (cursor < end) {
        if (*cursor > 0xf4) return false;
        const size_t remaining = (size_t)(end - cursor);
        const int codepoint = unicode_from_utf8(cursor, remaining < 4 ? (int)remaining : 4, &cursor);
        if (codepoint < 0 || codepoint > 0x10ffff || (codepoint >= 0xd800 && codepoint <= 0xdfff)) return false;
    }
    return true;
}

typedef struct javascript_export javascript_export;

typedef struct javascript_state {
    sulfur_embed_context *context;
    sulfur_embed_configuration config;
    JSRuntime *runtime;
    JSContext *js;
    JSValue object_prototype;
    JSValue native_modules;
    JSValue host_names;
    JSClassID array_buffer_class;
    JSClassID typed_array_classes[10];
    javascript_export *exports;
    atomic_bool interrupted;
    unsigned int depth;
    uint64_t started;
    sulfur_embed_error_kind stopped;
} javascript_state;

typedef struct javascript_reference {
    JSContext *js;
    JSValue value;
} javascript_reference;

typedef struct javascript_callback {
    sulfur_embed_native_function call;
    void *user;
    const sulfur_embed_native_class *constructor;
    sulfur_embed_value receiver;
} javascript_callback;

typedef struct javascript_buffer {
    size_t length;
    unsigned char *bytes;
    sulfur_embed_value backing;
} javascript_buffer;

struct javascript_export {
    javascript_state *state;
    javascript_export *next;
    sulfur_embed_value backing;
    void *identity;
};

static const JSTypedArrayEnum typed_arrays[] = {
    JS_TYPED_ARRAY_INT8, JS_TYPED_ARRAY_UINT8, JS_TYPED_ARRAY_INT16, JS_TYPED_ARRAY_UINT16,
    JS_TYPED_ARRAY_INT32, JS_TYPED_ARRAY_UINT32, JS_TYPED_ARRAY_BIG_INT64, JS_TYPED_ARRAY_BIG_UINT64,
    JS_TYPED_ARRAY_FLOAT32, JS_TYPED_ARRAY_FLOAT64,
};

static JSValue to_javascript(javascript_state *state, const sulfur_embed_value *value, size_t depth,
    sulfur_embed_value_budget *budget);
static sulfur_status from_javascript(javascript_state *state, JSValue value, sulfur_embed_value *result, size_t depth,
    sulfur_embed_value_budget *budget);

static void create_class(void)
{
    (void)JS_NewClassID(&capsule_class);
}

static void finalize_capsule(JSRuntime *runtime, JSValue value)
{
    (void)runtime;
    javascript_callback *callback = JS_GetOpaque(value, capsule_class);
    if (callback != NULL) {
        sulfur_embed_value_release(&callback->receiver);
        free(callback);
    }
}

static void release_reference(void *user)
{
    javascript_reference *reference = user;
    JS_FreeValue(reference->js, reference->value);
    free(reference);
}

static void release_export(JSRuntime *runtime, void *opaque, void *pointer)
{
    (void)runtime;
    (void)pointer;
    javascript_export *exported = opaque;
    javascript_export **link = &exported->state->exports;
    while (*link != NULL && *link != exported) {
        link = &(*link)->next;
    }
    if (*link == exported) {
        *link = exported->next;
    }
    sulfur_embed_value_release(&exported->backing);
    free(exported);
}

static void release_buffer_copy(void *user)
{
    javascript_buffer *buffer = user;
    sulfur_embed_value_release(&buffer->backing);
    free(buffer->bytes);
    free(buffer);
}

static JSValue native_callback(JSContext *js, JSValueConst receiver, int count,
    JSValueConst *arguments, int magic, JSValue *data)
{
    (void)receiver;
    (void)magic;
    javascript_state *state = JS_GetContextOpaque(js);
    javascript_callback *binding = JS_GetOpaque(data[0], capsule_class);
    sulfur_embed_value local[8] = {0};
    sulfur_embed_value *values = count <= 8 ? local : calloc((size_t)count, sizeof(*values));
    if (values == NULL) {
        return JS_ThrowOutOfMemory(js);
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    int used = 0;
    sulfur_embed_value_budget budget;
    sulfur_embed_value_budget_start(&budget, state->context);
    while (used < count && status == SULFUR_STATUS_SUCCESS) {
        status = from_javascript(state, arguments[used], &values[used], 0U, &budget);
        ++used;
    }
    sulfur_embed_value result = {0};
    sulfur_embed_diagnostic diagnostic = {0};
    if (status == SULFUR_STATUS_SUCCESS) {
        void *object = binding->receiver.kind == SULFUR_EMBED_NATIVE_OBJECT
            ? binding->receiver.as.native_object.object : NULL;
        status = binding->call(state->context, object, values, (size_t)count, &result, &diagnostic, binding->user);
        if (status == SULFUR_STATUS_SUCCESS && binding->constructor != NULL &&
            (result.kind != SULFUR_EMBED_NATIVE_OBJECT || result.as.native_object.type != binding->constructor)) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    sulfur_embed_value_budget_start(&budget, state->context);
    JSValue returned = status == SULFUR_STATUS_SUCCESS ? to_javascript(state, &result, 0U, &budget) :
        JS_ThrowTypeError(js, "%s", diagnostic.message[0] != '\0' ? diagnostic.message : "Native callback failed");
    sulfur_embed_value_release(&result);
    for (int i = 0; i < used; ++i) {
        sulfur_embed_value_release(&values[i]);
    }
    if (values != local) {
        free(values);
    }
    return returned;
}

static JSValue new_capsule(JSContext *js, const sulfur_embed_value *receiver)
{
    javascript_callback *callback = calloc(1U, sizeof(*callback));
    if (callback == NULL) {
        return JS_ThrowOutOfMemory(js);
    }
    if (receiver != NULL && sulfur_embed_value_retain(receiver, &callback->receiver) != SULFUR_STATUS_SUCCESS) {
        free(callback);
        return JS_ThrowTypeError(js, "Native object requires retained ownership");
    }
    JSValue capsule = JS_NewObjectClass(js, (int)capsule_class);
    if (JS_IsException(capsule)) {
        sulfur_embed_value_release(&callback->receiver);
        free(callback);
        return capsule;
    }
    JS_SetOpaque(capsule, callback);
    return capsule;
}

static JSValue make_callback(JSContext *js, sulfur_embed_native_function call, void *user,
    const sulfur_embed_value *receiver, const sulfur_embed_native_class *constructor, int arity)
{
    JSValue capsule = new_capsule(js, receiver);
    if (JS_IsException(capsule)) {
        return capsule;
    }
    javascript_callback *binding = JS_GetOpaque(capsule, capsule_class);
    binding->call = call;
    binding->user = user;
    binding->constructor = constructor;
    JSValue function = JS_NewCFunctionData(js, native_callback, arity, 0, 1, &capsule);
    JS_FreeValue(js, capsule);
    if (constructor != NULL && !JS_IsException(function)) {
        (void)JS_SetConstructorBit(js, function, true);
    }
    return function;
}

static JSValue export_object(JSContext *js, const sulfur_embed_value *value)
{
    const sulfur_embed_native_class *type = value->as.native_object.type;
    if (type == NULL) {
        return JS_ThrowTypeError(js, "Native object has no class");
    }
    JSValue object = new_capsule(js, value);
    if (JS_IsException(object)) {
        return object;
    }
    for (size_t i = 0U; i < type->method_count; ++i) {
        const sulfur_embed_native_method *method = &type->methods[i];
        JSValue function = make_callback(js, method->call, method->user, value, NULL, 0);
        if (JS_IsException(function) || JS_SetPropertyStr(js, object, method->name, function) < 0) {
            goto failed;
        }
    }
    for (size_t i = 0U; i < type->property_count; ++i) {
        const sulfur_embed_native_property *property = &type->properties[i];
        JSAtom name = JS_NewAtom(js, property->name);
        if (name == JS_ATOM_NULL) {
            goto failed;
        }
        JSValue get = property->get == NULL ? JS_UNDEFINED :
            make_callback(js, property->get, property->user, value, NULL, 0);
        JSValue set = property->set == NULL ? JS_UNDEFINED :
            make_callback(js, property->set, property->user, value, NULL, 1);
        int status = -1;
        if (JS_IsException(get) || JS_IsException(set)) {
            JS_FreeValue(js, get);
            JS_FreeValue(js, set);
        } else {
            status = JS_DefinePropertyGetSet(js, object, name, get, set, JS_PROP_ENUMERABLE);
        }
        JS_FreeAtom(js, name);
        if (status < 0) {
            goto failed;
        }
    }
    return object;

failed:
    JS_FreeValue(js, object);
    return JS_EXCEPTION;
}

static JSValue export_buffer(javascript_state *state, const sulfur_embed_value *value)
{
    JSContext *js = state->js;
    const sulfur_embed_buffer *buffer = &value->as.buffer;
    size_t length = 0U;
    const size_t width = sulfur_embed_element_size(buffer->element);
    const uint16_t one = 1;
    const sulfur_embed_byte_order native_order = *(const uint8_t *)&one == 1 ?
        SULFUR_EMBED_LITTLE_ENDIAN : SULFUR_EMBED_BIG_ENDIAN;
    const bool native = width == 1 || buffer->byte_order == SULFUR_EMBED_NATIVE_ENDIAN ||
        buffer->byte_order == native_order;
    if (sulfur_embed_buffer_contiguous(buffer, &length) != SULFUR_STATUS_SUCCESS ||
        buffer->dimensions != 1U || length > INT32_MAX) {
        return JS_ThrowTypeError(js, "Typed arrays require contiguous vectors");
    }
    uint8_t *address = buffer->data == NULL ? NULL : (uint8_t *)buffer->data + buffer->offset;
    if (!native || !buffer->writable || (uintptr_t)address % width != 0U || value->owner == NULL) {
        JSValue copy = JS_NewArrayBufferCopy(js, address, length);
        if (JS_IsException(copy)) {
            return copy;
        }
        if (!native && length != 0) {
            size_t capacity;
            uint8_t *bytes = JS_GetArrayBuffer(js, &capacity, copy);
            for (size_t i = 0; i < capacity; i += width) {
                for (size_t j = 0; j < width; ++j) {
                    bytes[i + j] = address[i + width - j - 1];
                }
            }
        }
        JSValue arguments[] = {copy, JS_UNDEFINED, JS_UNDEFINED};
        JSValue converted = JS_NewTypedArray(js, 3, arguments, typed_arrays[buffer->element]);
        JS_FreeValue(js, copy);
        return converted;
    }
    javascript_export *retained = calloc(1U, sizeof(*retained));
    if (retained == NULL) {
        return JS_ThrowOutOfMemory(js);
    }
    retained->state = state;
    if (sulfur_embed_value_retain(value, &retained->backing) != SULFUR_STATUS_SUCCESS) {
        free(retained);
        return JS_ThrowTypeError(js, "Could not retain typed-array storage");
    }
    JSValue array_buffer = JS_NewArrayBuffer(js, address, length, release_export, retained, false);
    if (JS_IsException(array_buffer)) {
        release_export(NULL, retained, NULL);
        return array_buffer;
    }
    retained->identity = JS_VALUE_GET_PTR(array_buffer);
    retained->next = state->exports;
    state->exports = retained;
    JSValue arguments[] = {array_buffer, JS_UNDEFINED, JS_UNDEFINED};
    JSValue converted = JS_NewTypedArray(js, 3, arguments, typed_arrays[buffer->element]);
    JS_FreeValue(js, array_buffer);
    return converted;
}

typedef struct javascript_out_frame {
    const sulfur_embed_value *value;
    JSValue object;
    size_t index;
} javascript_out_frame;

static size_t collection_count(const sulfur_embed_value *value)
{
    return value->kind == SULFUR_EMBED_ARRAY ? value->as.array.count :
        value->kind == SULFUR_EMBED_MAP ? value->as.map.count : 0U;
}

static bool charge_javascript(JSContext *js, const sulfur_embed_value *value, size_t depth,
    sulfur_embed_value_budget *budget)
{
    const size_t bytes = value->kind == SULFUR_EMBED_STRING ? value->as.string.size :
        value->kind == SULFUR_EMBED_BYTES ? value->as.bytes.size : 0U;
    if (sulfur_embed_value_budget_charge(budget, depth, collection_count(value), bytes) != SULFUR_STATUS_SUCCESS) {
        JS_ThrowRangeError(js, "Value exceeds the context's value budget");
        return false;
    }
    return true;
}

static JSValue to_javascript_value(javascript_state *state, const sulfur_embed_value *value);

/* Converts one value tree with an explicit stack, so nesting allowed by the budget does not consume the C stack.
 * Collections are created empty and filled as the walk reaches their items. */
static JSValue to_javascript(javascript_state *state, const sulfur_embed_value *value, size_t depth,
    sulfur_embed_value_budget *budget)
{
    JSContext *js = state->js;
    if (!charge_javascript(js, value, depth, budget)) {
        return JS_EXCEPTION;
    }
    JSValue root = to_javascript_value(state, value);
    if (JS_IsException(root) || collection_count(value) == 0U) {
        return root;
    }
    javascript_out_frame inline_frames[16];
    javascript_out_frame *frames = inline_frames;
    size_t capacity = sizeof(inline_frames) / sizeof(*inline_frames), count = 1U;
    frames[0] = (javascript_out_frame){value, root, 0U};
    while (count != 0U) {
        javascript_out_frame *frame = &frames[count - 1U];
        const bool array = frame->value->kind == SULFUR_EMBED_ARRAY;
        if (frame->index == collection_count(frame->value)) {
            --count;
            continue;
        }
        const size_t index = frame->index++;
        const sulfur_embed_pair *pair = array ? NULL : &frame->value->as.map.items[index];
        const sulfur_embed_value *child = array ? &frame->value->as.array.items[index] : &pair->value;
        JSAtom key = array ? JS_NewAtomUInt32(js, (uint32_t)index) :
            pair->key == NULL ? JS_ATOM_NULL : JS_NewAtomLen(js, pair->key, pair->key_size);
        if (key == JS_ATOM_NULL) {
            if (pair != NULL && pair->key == NULL) {
                JS_ThrowTypeError(js, "Invalid map key");
            }
            break;
        }
        JSValue item = charge_javascript(js, child, depth + count, budget) ? to_javascript_value(state, child) :
            JS_EXCEPTION;
        const JSValue object = frame->object;
        const int status = JS_IsException(item) ? -1 : JS_DefinePropertyValue(js, object, key, item, JS_PROP_C_W_E);
        JS_FreeAtom(js, key);
        if (status < 0) {
            break;
        }
        if (collection_count(child) != 0U) {
            if (count == capacity && !sulfur_embed_value_frames_grow((void **)&frames, &capacity, sizeof(*frames),
                inline_frames)) {
                JS_ThrowOutOfMemory(js);
                break;
            }
            frames[count++] = (javascript_out_frame){child, item, 0U};
        }
    }
    if (frames != inline_frames) {
        free(frames);
    }
    if (count != 0U) {
        JS_FreeValue(js, root);
        return JS_EXCEPTION;
    }
    return root;
}

/* Converts a scalar, or creates the empty JavaScript array or object for a collection. */
static JSValue to_javascript_value(javascript_state *state, const sulfur_embed_value *value)
{
    JSContext *js = state->js;
    switch (value->kind) {
    case SULFUR_EMBED_NULL:
        return JS_NULL;
    case SULFUR_EMBED_BOOL:
        return JS_NewBool(js, value->as.boolean);
    case SULFUR_EMBED_I64:
        return value->as.i64 < -INT64_C(9007199254740991) || value->as.i64 > INT64_C(9007199254740991)
            ? JS_NewBigInt64(js, value->as.i64) : JS_NewInt64(js, value->as.i64);
    case SULFUR_EMBED_U64:
        return value->as.u64 > UINT64_C(9007199254740991)
            ? JS_NewBigUint64(js, value->as.u64) : JS_NewInt64(js, (int64_t)value->as.u64);
    case SULFUR_EMBED_F64:
        return JS_NewFloat64(js, value->as.f64);
    case SULFUR_EMBED_STRING:
        if (valid_utf8(value->as.string.data, value->as.string.size)) {
            return JS_NewStringLen(js, value->as.string.data == NULL ? "" : value->as.string.data, value->as.string.size);
        }
        break;
    case SULFUR_EMBED_BYTES:
        if (value->as.bytes.data != NULL || value->as.bytes.size == 0U) {
            return JS_NewArrayBufferCopy(js, value->as.bytes.data, value->as.bytes.size);
        }
        break;
    case SULFUR_EMBED_BUFFER:
        return export_buffer(state, value);
    case SULFUR_EMBED_ARRAY:
    case SULFUR_EMBED_MAP: {
        bool array = value->kind == SULFUR_EMBED_ARRAY;
        size_t count = array ? value->as.array.count : value->as.map.count;
        if (count > UINT32_MAX || (count != 0U &&
            (array ? value->as.array.items == NULL : value->as.map.items == NULL))) {
            return JS_ThrowRangeError(js, "Invalid collection");
        }
        return array ? JS_NewArray(js) : JS_NewObjectProto(js, JS_NULL);
    }
    case SULFUR_EMBED_NATIVE_OBJECT:
        return export_object(js, value);
    case SULFUR_EMBED_RUNTIME_OBJECT:
    case SULFUR_EMBED_CALLABLE:
        if (value->as.runtime_object.context == state->context && value->as.runtime_object.object != NULL) {
            const javascript_reference *reference = value->as.runtime_object.object;
            return JS_DupValue(js, reference->value);
        }
        break;
    }
    return JS_ThrowTypeError(js, "Value cannot be converted into this JavaScript context");
}

static sulfur_status import_buffer(javascript_state *state, JSValue object, sulfur_embed_element type,
                                    sulfur_embed_value *result)
{
    JSContext *js = state->js;
    size_t offset = 0U, size = 0U, width = 0U, capacity = 0U;
    JSValue buffer = JS_GetTypedArrayBuffer(js, object, &offset, &size, &width);
    if (JS_IsException(buffer)) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    const uint8_t *bytes = JS_GetArrayBuffer(js, &capacity, buffer);
    if ((bytes == NULL && capacity != 0U) || offset > capacity || size > capacity - offset ||
        width != sulfur_embed_element_size(type)) {
        JS_FreeValue(js, buffer);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    javascript_buffer *owned = calloc(1U, sizeof(*owned));
    if (owned == NULL) {
        JS_FreeValue(js, buffer);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    void *address = NULL;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    javascript_export *exported = state->exports;
    while (exported != NULL && exported->identity != JS_VALUE_GET_PTR(buffer)) {
        exported = exported->next;
    }
    if (exported != NULL) {
        status = sulfur_embed_value_retain(&exported->backing, &owned->backing);
        address = bytes == NULL ? NULL : (void *)(bytes + offset);
    } else {
        owned->bytes = malloc(size == 0U ? 1U : size);
        if (owned->bytes == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        } else if (size != 0U) {
            memcpy(owned->bytes, bytes + offset, size);
        }
        address = owned->bytes;
    }
    JS_FreeValue(js, buffer);
    if (status != SULFUR_STATUS_SUCCESS) {
        release_buffer_copy(owned);
        return status;
    }
    owned->length = size / width;
    sulfur_embed_value value = {
        .kind = SULFUR_EMBED_BUFFER, .as.buffer = {.data = address, .size = size,
            .element = type, .alignment = width, .dimensions = 1U, .shape = &owned->length, .writable = true},
    };
    status = sulfur_embed_value_own(&value, release_buffer_copy, owned);
    if (status != SULFUR_STATUS_SUCCESS) {
        release_buffer_copy(owned);
    } else {
        *result = value;
    }
    return status;
}

typedef struct javascript_in_frame {
    JSValue object;
    JSPropertyEnum *properties;
    sulfur_embed_value *items, *result;
    sulfur_embed_pair *pairs;
    uint32_t count, index;
    bool array, open;
} javascript_in_frame;

static sulfur_status from_javascript_value(javascript_state *state, JSValue value, sulfur_embed_value *result,
    size_t depth, sulfur_embed_value_budget *budget, javascript_in_frame *frame);

static void close_import(JSContext *js, javascript_in_frame *frame)
{
    for (uint32_t i = 0; i < frame->index; ++i) {
        if (frame->array) {
            sulfur_embed_value_release(&frame->items[i]);
        } else {
            if (frame->pairs[i].key != NULL) {
                JS_FreeCString(js, frame->pairs[i].key);
            }
            sulfur_embed_value_release(&frame->pairs[i].value);
        }
    }
    free(frame->items);
    free(frame->pairs);
    JS_FreePropertyEnum(js, frame->properties, frame->array ? 0U : frame->count);
    JS_FreeValue(js, frame->object);
    frame->open = false;
}

/* Opens an array or plain object for import: lists and charges its items and allocates their slots. */
static sulfur_status open_import(javascript_state *state, JSValue object, bool array, sulfur_embed_value *result,
    sulfur_embed_value_budget *budget, javascript_in_frame *frame)
{
    JSContext *js = state->js;
    JSPropertyEnum *properties = NULL;
    uint32_t count = 0U;
    if (array) {
        JSValue length = JS_GetPropertyStr(js, object, "length");
        int status = JS_IsException(length) ? -1 : JS_ToUint32(js, &count, length);
        JS_FreeValue(js, length);
        if (status < 0) {
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
    } else if (JS_GetOwnPropertyNames(js, &properties, &count, object,
                                      JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    const sulfur_status charged = sulfur_embed_value_budget_items(budget, count,
        array ? sizeof(sulfur_embed_value) : sizeof(sulfur_embed_pair));
    if (charged != SULFUR_STATUS_SUCCESS) {
        JS_FreePropertyEnum(js, properties, array ? 0U : count);
        return charged;
    }
    *frame = (javascript_in_frame){.object = JS_DupValue(js, object), .properties = properties, .result = result,
        .count = count, .array = array, .open = true};
    if (array) {
        frame->items = calloc(count == 0U ? 1U : count, sizeof(*frame->items));
    } else {
        frame->pairs = calloc(count == 0U ? 1U : count, sizeof(*frame->pairs));
    }
    if (array ? frame->items == NULL : frame->pairs == NULL) {
        close_import(js, frame);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    return SULFUR_STATUS_SUCCESS;
}

/* Converts a JavaScript value tree with an explicit stack of open collections. Each collection is copied into
 * its owned value once all of its items are converted. */
static sulfur_status from_javascript(javascript_state *state, JSValue value, sulfur_embed_value *result, size_t depth,
    sulfur_embed_value_budget *budget)
{
    JSContext *js = state->js;
    javascript_in_frame inline_frames[16];
    javascript_in_frame *frames = inline_frames;
    size_t capacity = sizeof(inline_frames) / sizeof(*inline_frames);
    frames[0].open = false;
    sulfur_status status = from_javascript_value(state, value, result, depth, budget, &frames[0]);
    size_t count = status == SULFUR_STATUS_SUCCESS && frames[0].open ? 1U : 0U;
    while (count != 0U && status == SULFUR_STATUS_SUCCESS) {
        javascript_in_frame *frame = &frames[count - 1U];
        if (frame->index == frame->count) {
            const sulfur_embed_value collection = frame->array
                ? (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY, .as.array = {frame->items, frame->count}}
                : (sulfur_embed_value){.kind = SULFUR_EMBED_MAP, .as.map = {frame->pairs, frame->count}};
            status = sulfur_embed_value_retain(&collection, frame->result);
            close_import(js, frame);
            --count;
            continue;
        }
        const uint32_t index = frame->index++;
        if (!frame->array) {
            JSValue key = JS_AtomToString(js, frame->properties[index].atom);
            frame->pairs[index].key = JS_IsException(key) ? NULL :
                JS_ToCStringLen(js, &frame->pairs[index].key_size, key);
            JS_FreeValue(js, key);
            if (frame->pairs[index].key == NULL) {
                status = SULFUR_STATUS_INVALID_PROGRAM;
                break;
            }
            status = sulfur_embed_value_budget_bytes(budget, frame->pairs[index].key_size + 1U);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
        }
        if (count == capacity && !sulfur_embed_value_frames_grow((void **)&frames, &capacity, sizeof(*frames),
            inline_frames)) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
            break;
        }
        frame = &frames[count - 1U];
        JSValue item = frame->array ? JS_GetPropertyUint32(js, frame->object, index) :
            JS_GetProperty(js, frame->object, frame->properties[index].atom);
        frames[count].open = false;
        status = from_javascript_value(state, item, frame->array ? &frame->items[index] : &frame->pairs[index].value,
            depth + count, budget, &frames[count]);
        JS_FreeValue(js, item);
        if (status == SULFUR_STATUS_SUCCESS && frames[count].open) {
            ++count;
        }
    }
    while (count != 0U) {
        close_import(js, &frames[--count]);
    }
    if (frames != inline_frames) {
        free(frames);
    }
    return status;
}

/* Converts a scalar or opaque value into result, or opens frame for an array or plain object. */
static sulfur_status from_javascript_value(javascript_state *state, JSValue value, sulfur_embed_value *result,
    size_t depth, sulfur_embed_value_budget *budget, javascript_in_frame *frame)
{
    JSContext *js = state->js;
    if (JS_IsException(value)) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    const sulfur_status charged = sulfur_embed_value_budget_charge(budget, depth, 0U, 0U);
    if (charged != SULFUR_STATUS_SUCCESS) {
        return charged;
    }
    if (JS_IsNull(value) || JS_IsUndefined(value)) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (JS_IsBool(value)) {
        *result = (sulfur_embed_value){.kind = SULFUR_EMBED_BOOL, .as.boolean = JS_ToBool(js, value) != 0};
        return SULFUR_STATUS_SUCCESS;
    }
    if (JS_IsNumber(value)) {
        if (JS_VALUE_GET_TAG(value) == JS_TAG_INT) {
            *result = (sulfur_embed_value){.kind = SULFUR_EMBED_I64, .as.i64 = JS_VALUE_GET_INT(value)};
        } else {
            result->kind = SULFUR_EMBED_F64;
            if (JS_ToFloat64(js, &result->as.f64, value) < 0) {
                return SULFUR_STATUS_INVALID_PROGRAM;
            }
        }
        return SULFUR_STATUS_SUCCESS;
    }
    if (JS_IsString(value) || JS_IsBigInt(js, value)) {
        size_t length = 0U;
        const char *text = JS_ToCStringLen(js, &length, value);
        if (text == NULL) {
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        if (JS_IsString(value)) {
            const sulfur_embed_value string = {.kind = SULFUR_EMBED_STRING, .as.string = {text, length}};
            status = !valid_utf8(text, length) ? SULFUR_STATUS_INVALID_ARGUMENT :
                sulfur_embed_value_budget_bytes(budget, length + 1U);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_embed_value_retain(&string, result);
            }
        } else {
            errno = 0;
            if (text[0] == '-') {
                intmax_t number = strtoimax(text, NULL, 10);
                if (errno == 0 && number >= INT64_MIN) {
                    *result = (sulfur_embed_value){.kind = SULFUR_EMBED_I64, .as.i64 = (int64_t)number};
                } else {
                    status = SULFUR_STATUS_INVALID_RANGE;
                }
            } else {
                uintmax_t number = strtoumax(text, NULL, 10);
                if (errno == 0 && number <= UINT64_MAX) {
                    *result = (sulfur_embed_value){.kind = SULFUR_EMBED_U64, .as.u64 = (uint64_t)number};
                } else {
                    status = SULFUR_STATUS_INVALID_RANGE;
                }
            }
        }
        JS_FreeCString(js, text);
        return status;
    }
    if (!JS_IsObject(value)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    JSClassID id = JS_GetClassID(value);
    javascript_callback *native = JS_GetOpaque(value, capsule_class);
    if (native != NULL && native->receiver.kind == SULFUR_EMBED_NATIVE_OBJECT) {
        return sulfur_embed_value_retain(&native->receiver, result);
    }
    if (id == state->array_buffer_class) {
        size_t length = 0U;
        const void *bytes = JS_GetArrayBuffer(js, &length, value);
        if (bytes == NULL && JS_HasException(js)) {
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
        sulfur_embed_value buffer = {.kind = SULFUR_EMBED_BYTES, .as.bytes = {bytes, length}};
        const sulfur_status status = sulfur_embed_value_budget_bytes(budget, length);
        return status == SULFUR_STATUS_SUCCESS ? sulfur_embed_value_retain(&buffer, result) : status;
    }
    for (size_t i = 0U; i < sizeof(typed_arrays) / sizeof(typed_arrays[0]); ++i) {
        if (id == state->typed_array_classes[i]) {
            return import_buffer(state, value, (sulfur_embed_element)i, result);
        }
    }
    if (JS_IsArray(js, value) > 0) {
        return open_import(state, value, true, result, budget, frame);
    }
    bool callable = JS_IsFunction(js, value);
    if (!callable) {
        JSValue prototype = JS_GetPrototype(js, value);
        if (JS_IsException(prototype)) {
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
        bool plain = JS_IsNull(prototype) || JS_StrictEq(js, prototype, state->object_prototype);
        JS_FreeValue(js, prototype);
        if (plain) {
            return open_import(state, value, false, result, budget, frame);
        }
    }
    javascript_reference *reference = malloc(sizeof(*reference));
    if (reference == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *reference = (javascript_reference){js, JS_DupValue(js, value)};
    sulfur_status status = sulfur_embed_value_runtime_object(state->context,
        callable ? SULFUR_EMBED_CALLABLE : SULFUR_EMBED_RUNTIME_OBJECT,
        reference, release_reference, reference, result);
    if (status != SULFUR_STATUS_SUCCESS) {
        release_reference(reference);
    }
    return status;
}

static int poll_interrupt(JSRuntime *runtime, void *user)
{
    (void)runtime;
    javascript_state *state = user;
    if (atomic_exchange(&state->interrupted, false)) {
        state->stopped = SULFUR_EMBED_ERROR_INTERRUPTED;
    } else if (state->config.time_limit_ns != 0U &&
               sulfur_embed_monotonic_ns() - state->started >= state->config.time_limit_ns) {
        state->stopped = SULFUR_EMBED_ERROR_TIME_LIMIT;
    }
    return state->stopped != SULFUR_EMBED_ERROR_NONE;
}

static char *normalize_module(JSContext *js, const char *base, const char *name, void *user)
{
    (void)base;
    javascript_state *state = user;
    if (!sulfur_embed_module_allowed(&state->config, name)) {
        JS_ThrowReferenceError(js, "Module loading denied: %s", name);
        state->stopped = SULFUR_EMBED_ERROR_POLICY;
        return NULL;
    }
    return js_strdup(js, name);
}

static int native_module_exports(JSContext *js, JSModuleDef *module, JSValue space, bool declare)
{
    JSPropertyEnum *properties = NULL;
    uint32_t count = 0U;
    if (JS_GetOwnPropertyNames(js, &properties, &count, space, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
        return -1;
    }
    int status = 0;
    for (uint32_t i = 0U; i < count && status == 0; ++i) {
        const char *name = JS_AtomToCString(js, properties[i].atom);
        if (name == NULL) {
            status = -1;
        } else if (declare) {
            status = JS_AddModuleExport(js, module, name);
        } else {
            JSValue value = JS_GetProperty(js, space, properties[i].atom);
            status = JS_IsException(value) ? -1 : JS_SetModuleExport(js, module, name, value);
        }
        if (name != NULL) {
            JS_FreeCString(js, name);
        }
    }
    JS_FreePropertyEnum(js, properties, count);
    return status;
}

static int initialize_native_module(JSContext *js, JSModuleDef *module)
{
    JSValue space = JS_GetModulePrivateValue(js, module);
    int status = native_module_exports(js, module, space, false);
    JS_FreeValue(js, space);
    return status;
}

static JSModuleDef *load_native_module(JSContext *js, const char *name, void *user)
{
    javascript_state *state = user;
    JSValue space = JS_GetPropertyStr(js, state->native_modules, name);
    if (JS_IsException(space)) {
        return NULL;
    }
    if (JS_IsUndefined(space)) {
        JS_ThrowReferenceError(js, "Module is not loaded: %s", name);
        return NULL;
    }
    JSModuleDef *module = JS_NewCModule(js, name, initialize_native_module);
    if (module == NULL || native_module_exports(js, module, space, true) != 0) {
        JS_FreeValue(js, space);
        return NULL;
    }
    (void)JS_SetModulePrivateValue(js, module, space);
    return module;
}

static sulfur_status create(sulfur_embed_context *context, const sulfur_embed_configuration *config,
                             void **state, sulfur_embed_diagnostic *diagnostic)
{
    (void)diagnostic;
    javascript_state *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->context = context;
    created->config = *config;
    atomic_init(&created->interrupted, false);
    *state = created;
    return SULFUR_STATUS_SUCCESS;
}

static void release_runtime(javascript_state *state)
{
    if (state->js != NULL) {
        JS_FreeValue(state->js, state->object_prototype);
        JS_FreeValue(state->js, state->native_modules);
        JS_FreeValue(state->js, state->host_names);
        state->host_names = JS_UNDEFINED;
        state->object_prototype = JS_UNDEFINED;
        JS_FreeContext(state->js);
        state->js = NULL;
    }
    if (state->runtime != NULL) {
        JS_FreeRuntime(state->runtime);
        state->runtime = NULL;
    }
}

/* Names the runtime and host bindings define on the global object are never script state. */
static bool remember_host_names(javascript_state *state)
{
    JSContext *js = state->js;
    JSValue global = JS_GetGlobalObject(js);
    JSPropertyEnum *properties = NULL;
    uint32_t count = 0U;
    bool remembered = JS_GetOwnPropertyNames(js, &properties, &count, global, JS_GPN_STRING_MASK) >= 0;
    for (uint32_t i = 0U; remembered && i < count; ++i) {
        remembered = JS_SetProperty(js, state->host_names, properties[i].atom, JS_TRUE) >= 0;
    }
    if (properties != NULL) JS_FreePropertyEnum(js, properties, count);
    JS_FreeValue(js, global);
    return remembered;
}

/*
 * Lists the script's own global variables: enumerable global properties that hold data
 * rather than functions or classes and that neither the runtime nor a host binding defined.
 * Top-level let and const declarations are not global properties in JavaScript; scripts
 * expose such state through the sulfur_capture_state and sulfur_restore_state hooks.
 */
static JSValue list_variables(javascript_state *state)
{
    JSContext *js = state->js;
    JSValue global = JS_GetGlobalObject(js);
    JSValue names = JS_NewArray(js);
    JSPropertyEnum *properties = NULL;
    uint32_t count = 0U, used = 0U;
    if (JS_IsException(names) ||
        JS_GetOwnPropertyNames(js, &properties, &count, global, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
        JS_FreeValue(js, global);
        JS_FreeValue(js, names);
        return JS_EXCEPTION;
    }
    for (uint32_t i = 0U; i < count; ++i) {
        const int host = JS_HasProperty(js, state->host_names, properties[i].atom);
        if (host != 0) continue;
        JSValue value = JS_GetProperty(js, global, properties[i].atom);
        const bool data = !JS_IsException(value) && !JS_IsFunction(js, value) && !JS_IsUndefined(value);
        JS_FreeValue(js, value);
        if (!data) {
            JS_FreeValue(js, JS_GetException(js));
            continue;
        }
        if (JS_SetPropertyUint32(js, names, used++, JS_AtomToString(js, properties[i].atom)) < 0) {
            JS_FreeValue(js, names);
            names = JS_EXCEPTION;
            break;
        }
    }
    JS_FreePropertyEnum(js, properties, count);
    JS_FreeValue(js, global);
    return names;
}

static sulfur_status initialize(void *user, sulfur_embed_diagnostic *diagnostic)
{
    javascript_state *state = user;
    static const JSClassDef capsule = {.class_name = "SulfurNative", .finalizer = finalize_capsule};
    call_once(&class_once, create_class);
    state->runtime = JS_NewRuntime();
    state->object_prototype = JS_UNDEFINED;
    state->native_modules = JS_UNDEFINED;
    state->host_names = JS_UNDEFINED;
    if (state->runtime == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (state->config.memory_limit_bytes != 0U) {
        JS_SetMemoryLimit(state->runtime, state->config.memory_limit_bytes);
    }
    const sulfur_embed_javascript_configuration *config = state->config.adapter_config;
    if (config != NULL && config->stack_limit_bytes != 0) {
        JS_SetMaxStackSize(state->runtime, config->stack_limit_bytes);
    }
    JS_SetInterruptHandler(state->runtime, poll_interrupt, state);
    JS_SetModuleLoaderFunc(state->runtime, sulfur_embed_module_policy_active(&state->config) ? normalize_module : NULL,
                           load_native_module, state);
    if (JS_NewClass(state->runtime, capsule_class, &capsule) == 0) {
        state->js = JS_NewContext(state->runtime);
    }
    if (state->js != NULL) {
        JSContext *js = state->js;
        JS_SetContextOpaque(js, state);
        state->native_modules = JS_NewObjectProto(js, JS_NULL);
        state->host_names = JS_NewObjectProto(js, JS_NULL);
        if (JS_IsException(state->native_modules) || JS_IsException(state->host_names) ||
            !remember_host_names(state)) {
            goto failed;
        }
        JSValue object = JS_NewObject(js);
        JSValue buffer = JS_NewArrayBufferCopy(js, NULL, 0U);
        if (!JS_IsException(object) && !JS_IsException(buffer)) {
            state->object_prototype = JS_GetPrototype(js, object);
            state->array_buffer_class = JS_GetClassID(buffer);
        }
        JS_FreeValue(js, buffer);
        JS_FreeValue(js, object);
        if (!JS_IsUndefined(state->object_prototype) && !JS_IsException(state->object_prototype)) {
            for (size_t i = 0; i < sizeof(typed_arrays) / sizeof(typed_arrays[0]); ++i) {
                JSValue zero = JS_NewInt32(js, 0);
                JSValue array = JS_NewTypedArray(js, 1, &zero, typed_arrays[i]);
                if (JS_IsException(array)) {
                    goto failed;
                }
                state->typed_array_classes[i] = JS_GetClassID(array);
                JS_FreeValue(js, array);
            }
            return SULFUR_STATUS_SUCCESS;
        }
    }

failed:
    diagnostic->kind = SULFUR_EMBED_ERROR_RUNTIME;
    strcpy(diagnostic->message, "Could not initialize QuickJS");
    release_runtime(state);
    return SULFUR_STATUS_INITIALIZATION_FAILED;
}

static void destroy(void *user)
{
    javascript_state *state = user;
    if (state != NULL) {
        release_runtime(state);
        free(state);
    }
}

static void interrupt(void *user)
{
    javascript_state *state = user;
    atomic_store(&state->interrupted, true);
}

static void *native(void *user)
{
    return ((javascript_state *)user)->js;
}

static JSValue lookup(JSContext *js, const char *name, JSValue *receiver)
{
    *receiver = JS_GetGlobalObject(js);
    const char *dot;
    while ((dot = strchr(name, '.')) != NULL) {
        JSAtom atom = JS_NewAtomLen(js, name, (size_t)(dot - name));
        if (atom == JS_ATOM_NULL) {
            return JS_EXCEPTION;
        }
        JSValue next = JS_GetProperty(js, *receiver, atom);
        JS_FreeAtom(js, atom);
        if (JS_IsException(next)) {
            return next;
        }
        JS_FreeValue(js, *receiver);
        *receiver = next;
        name = dot + 1;
    }
    return JS_GetPropertyStr(js, *receiver, name);
}

static JSValue call(javascript_state *state, const sulfur_embed_request *request)
{
    JSContext *js = state->js;
    if (request->as.call.count > INT_MAX || request->as.call.count > SIZE_MAX / sizeof(JSValue)) {
        return JS_ThrowRangeError(js, "Too many arguments");
    }
    JSValue receiver = JS_UNDEFINED;
    sulfur_embed_value_budget budget;
    sulfur_embed_value_budget_start(&budget, state->context);
    JSValue function = request->as.call.callable == NULL
        ? lookup(js, request->as.call.name, &receiver)
        : to_javascript(state, request->as.call.callable, 0U, &budget);
    JSValue returned = JS_EXCEPTION;
    JSValue local[8];
    JSValue *arguments = request->as.call.count <= 8U ? local :
        malloc(request->as.call.count * sizeof(*arguments));
    size_t used = 0U;
    if (arguments == NULL) {
        returned = JS_ThrowOutOfMemory(js);
    } else if (!JS_IsException(function)) {
        for (; used < request->as.call.count; ++used) {
            arguments[used] = to_javascript(state, &request->as.call.arguments[used], 0U, &budget);
            if (JS_IsException(arguments[used])) {
                break;
            }
        }
        if (used == request->as.call.count) {
            returned = JS_Call(js, function, receiver, (int)used, arguments);
        }
    }
    for (size_t i = 0U; i < used; ++i) {
        JS_FreeValue(js, arguments[i]);
    }
    if (arguments != local) {
        free(arguments);
    }
    JS_FreeValue(js, function);
    JS_FreeValue(js, receiver);
    return returned;
}

static JSValue bind(javascript_state *state, const sulfur_embed_binding *bindings, size_t count)
{
    JSContext *js = state->js;
    JSValue global = JS_GetGlobalObject(js);
    JSValue result = JS_UNDEFINED;
    for (size_t i = 0U; i < count; ++i) {
        const sulfur_embed_binding *binding = &bindings[i];
        JSValue space = binding->space == NULL ? JS_DupValue(js, global) :
            JS_GetPropertyStr(js, state->native_modules, binding->space);
        if (JS_IsUndefined(space) && binding->space != NULL) {
            space = JS_NewObjectProto(js, JS_NULL);
            if (!JS_IsException(space) &&
                (JS_SetPropertyStr(js, global, binding->space, JS_DupValue(js, space)) < 0 ||
                 JS_SetPropertyStr(js, state->native_modules, binding->space, JS_DupValue(js, space)) < 0)) {
                JS_FreeValue(js, space);
                space = JS_EXCEPTION;
            }
        }
        if (JS_IsException(space)) {
            result = JS_EXCEPTION;
            break;
        }
        JSValue value;
        if (binding->kind == SULFUR_EMBED_BIND_FUNCTION) {
            value = make_callback(js, binding->as.function.call, binding->as.function.user, NULL, NULL, 0);
        } else if (binding->kind == SULFUR_EMBED_BIND_CLASS) {
            const sulfur_embed_native_class *type = binding->as.native_class;
            value = make_callback(js, type->construct, type->user, NULL, type, 0);
        } else {
            sulfur_embed_value_budget budget;
            sulfur_embed_value_budget_start(&budget, state->context);
            value = to_javascript(state, &binding->as.constant, 0U, &budget);
        }
        if (JS_IsException(value) || JS_SetPropertyStr(js, space, binding->name, value) < 0 ||
            JS_SetPropertyStr(js, state->host_names, binding->space != NULL ? binding->space : binding->name,
                JS_TRUE) < 0) {
            result = JS_EXCEPTION;
        }
        JS_FreeValue(js, space);
        if (JS_IsException(result)) {
            break;
        }
    }
    JS_FreeValue(js, global);
    return result;
}

static void report(javascript_state *state, sulfur_status status, sulfur_embed_diagnostic *diagnostic)
{
    JSContext *js = state->js;
    diagnostic->kind = state->stopped != SULFUR_EMBED_ERROR_NONE ? state->stopped :
        JS_HasException(js) ? SULFUR_EMBED_ERROR_RUNTIME : SULFUR_EMBED_ERROR_CONVERSION;
    if (JS_HasException(js)) {
        JSValue exception = JS_GetException(js);
        const char *message = JS_ToCString(js, exception);
        if (message != NULL) {
            snprintf(diagnostic->message, sizeof(diagnostic->message), "%s", message);
            JS_FreeCString(js, message);
        }
        if (JS_IsObject(exception) && !JS_HasException(js)) {
            JSValue stack = JS_GetPropertyStr(js, exception, "stack");
            if (JS_IsString(stack)) {
                const char *detail = JS_ToCString(js, stack);
                if (detail != NULL) {
                    snprintf(diagnostic->detail, sizeof(diagnostic->detail), "%s", detail);
                    JS_FreeCString(js, detail);
                }
            }
            JS_FreeValue(js, stack);
        }
        JS_FreeValue(js, exception);
        if (JS_HasException(js)) {
            JS_FreeValue(js, JS_GetException(js));
        }
    }
    if (diagnostic->message[0] == '\0') {
        snprintf(diagnostic->message, sizeof(diagnostic->message), "QuickJS operation failed (%d)", status);
    }
}

static sulfur_status execute(void *user, const sulfur_embed_request *request,
    sulfur_embed_value *result, sulfur_embed_diagnostic *diagnostic)
{
    javascript_state *state = user;
    JSContext *js = state->js;
    if (state->depth++ == 0U) {
        state->started = sulfur_embed_monotonic_ns();
        state->stopped = SULFUR_EMBED_ERROR_NONE;
    }
    JSValue value = JS_UNDEFINED;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    switch (request->operation) {
    case SULFUR_EMBED_EVALUATE:
    case SULFUR_EMBED_LOAD_MODULE: {
        bool module = request->operation == SULFUR_EMBED_LOAD_MODULE;
        size_t size = module ? request->as.module.size : request->as.evaluate.size;
        const char *filename = module ? request->as.module.name : request->as.evaluate.filename;
        char *source = sulfur_embed_copy_source(module ? request->as.module.source : request->as.evaluate.source, size);
        if (source == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        } else {
            value = JS_Eval(js, source, size, filename == NULL ? "<embedded>" : filename,
                            module ? JS_EVAL_TYPE_MODULE : JS_EVAL_TYPE_GLOBAL);
            free(source);
        }
        break;
    }
    case SULFUR_EMBED_LOAD_SOURCE_FILE: {
        char *source = NULL;
        size_t length = 0U;
        const char *path = request->as.file.path;
        status = sulfur_embed_read_source(path, &source, &length, diagnostic);
        if (status == SULFUR_STATUS_SUCCESS) {
            int flags = sulfur_embed_source_suffix(path, ".mjs") ? JS_EVAL_TYPE_MODULE : JS_EVAL_TYPE_GLOBAL;
            value = JS_Eval(js, source, length, path, flags);
            free(source);
        }
        break;
    }
    case SULFUR_EMBED_LOAD_ARTIFACT:
        value = JS_ReadObject(js, request->as.artifact.data, request->as.artifact.size, JS_READ_OBJ_BYTECODE);
        if (!JS_IsException(value)) {
            int tag = JS_VALUE_GET_TAG(value);
            if (tag == JS_TAG_MODULE && JS_ResolveModule(js, value) < 0) {
                JS_FreeValue(js, value);
                value = JS_EXCEPTION;
            } else if (tag == JS_TAG_MODULE || tag == JS_TAG_FUNCTION_BYTECODE) {
                value = JS_EvalFunction(js, value);
            } else {
                JS_FreeValue(js, value);
                value = JS_ThrowTypeError(js, "Expected a QuickJS code artifact");
            }
        }
        break;
    case SULFUR_EMBED_CALL:
        value = call(state, request);
        break;
    case SULFUR_EMBED_REGISTER_BINDINGS:
        value = bind(state, request->as.bind.bindings, request->as.bind.count);
        break;
    case SULFUR_EMBED_READ: {
        JSValue receiver;
        value = lookup(js, request->as.variable.name, &receiver);
        JS_FreeValue(js, receiver);
        break;
    }
    case SULFUR_EMBED_WRITE: {
        JSValue global = JS_GetGlobalObject(js);
        sulfur_embed_value_budget budget;
        sulfur_embed_value_budget_start(&budget, state->context);
        JSValue assigned = to_javascript(state, request->as.variable.value, 0U, &budget);
        if (JS_IsException(assigned) || JS_SetPropertyStr(js, global, request->as.variable.name, assigned) < 0) {
            value = JS_EXCEPTION;
        }
        JS_FreeValue(js, global);
        break;
    }
    case SULFUR_EMBED_PROCESS_TASKS: {
        size_t limit = request->as.tasks.limit == 0U ? 64U : request->as.tasks.limit;
        size_t processed = 0U;
        JSContext *job_context = NULL;
        int job_result = 0;
        while (processed < limit && (job_result = JS_ExecutePendingJob(state->runtime, &job_context)) > 0) {
            ++processed;
        }
        if (request->as.tasks.processed != NULL) {
            *request->as.tasks.processed = processed;
        }
        if (job_result < 0) {
            value = JS_EXCEPTION;
        }
        break;
    }
    case SULFUR_EMBED_COLLECT:
        JS_RunGC(state->runtime);
        break;
    case SULFUR_EMBED_LIST_VARIABLES:
        value = list_variables(state);
        break;
    default:
        status = SULFUR_STATUS_UNSUPPORTED;
        break;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        if (!JS_IsException(value) && JS_PromiseState(js, value) == JS_PROMISE_REJECTED &&
            request->operation == SULFUR_EMBED_LOAD_MODULE) {
            JSValue reason = JS_PromiseResult(js, value);
            JS_FreeValue(js, value);
            value = JS_Throw(js, reason);
        }
        sulfur_embed_value_budget budget;
        sulfur_embed_value_budget_start(&budget, state->context);
        status = from_javascript(state, value, result, 0U, &budget);
    }
    JS_FreeValue(js, value);
    if (status != SULFUR_STATUS_SUCCESS && diagnostic->kind == SULFUR_EMBED_ERROR_NONE) {
        report(state, status, diagnostic);
    }
    --state->depth;
    return status;
}

static sulfur_status acquire_thread(void *user)
{
    javascript_state *state = user;
    if (state->runtime != NULL) {
        JS_UpdateStackTop(state->runtime);
    }
    return SULFUR_STATUS_SUCCESS;
}

const sulfur_embed_adapter *sulfur_embed_javascript_adapter(void)
{
    static const sulfur_embed_adapter adapter = {
        .abi_version = SULFUR_EMBED_ABI_VERSION, .struct_size = sizeof(adapter),
        .name = "javascript", .version = "QuickJS 2026-06-04",
        .capabilities = (SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_REGISTER_TYPED_BINDING) - 1U) |
            SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_LIST_VARIABLES) | SULFUR_EMBED_MULTIPLE_CONTEXTS | SULFUR_EMBED_INTERRUPTIBLE | SULFUR_EMBED_REENTRANT |
            SULFUR_EMBED_TIME_LIMIT | SULFUR_EMBED_MEMORY_LIMIT | SULFUR_EMBED_MODULE_POLICY |
            SULFUR_EMBED_ISOLATED_CONTEXTS | SULFUR_EMBED_CONCURRENT_CONTEXTS |
            SULFUR_EMBED_THREAD_HANDOFF | SULFUR_EMBED_RESTRICTED_EXECUTION | SULFUR_EMBED_TYPED_ARRAYS |
            SULFUR_EMBED_TYPED_MAPS | SULFUR_EMBED_TYPED_BUFFERS | SULFUR_EMBED_TYPED_OPTIONALS | SULFUR_EMBED_TYPED_CALLABLES,
        .create = create, .initialize = initialize, .destroy = destroy, .execute = execute,
        .interrupt = interrupt, .native = native, .acquire_thread = acquire_thread,
    };
    return &adapter;
}
