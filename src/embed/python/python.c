#define _GNU_SOURCE
#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <marshal.h>

#include <sulfur/embed/binding.h>
#include <sulfur/embed/python.h>

#include "../adapter_internal.h"

#include <limits.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>

typedef struct python_state {
    sulfur_embed_context *context;
    sulfur_embed_configuration config;
    sulfur_embed_python_configuration python_config;
    PyThreadState *thread;
    PyInterpreterState *interpreter;
    PyObject *globals;
    PyObject *host_names;
    PyObject *buffer_type;
    PyObject *object_type;
    PyObject *trace_capsule;
    atomic_bool interrupted;
    sulfur_embed_error_kind stopped;
    unsigned int depth;
    uint64_t started;
    bool transferring;
} python_state;

typedef struct python_scope {
    PyThreadState *previous;
    bool attached;
} python_scope;

typedef struct python_reference {
    python_state *state;
    PyObject *object;
} python_reference;

typedef struct python_imported_buffer {
    python_state *state;
    Py_buffer view;
    size_t shape[SULFUR_EMBED_MAX_DIMENSIONS];
    ptrdiff_t strides[SULFUR_EMBED_MAX_DIMENSIONS];
} python_imported_buffer;

typedef struct python_holder {
    PyObject_HEAD
    sulfur_embed_value value;
    python_state *state;
    Py_ssize_t shape[SULFUR_EMBED_MAX_DIMENSIONS];
    Py_ssize_t strides[SULFUR_EMBED_MAX_DIMENSIONS];
    Py_ssize_t length;
    char format[3];
} python_holder;

typedef struct python_callback {
    PyMethodDef method;
    python_state *state;
    sulfur_embed_native_function call;
    void *user;
    const sulfur_embed_native_class *constructor;
    sulfur_embed_value receiver;
} python_callback;

static once_flag process_once = ONCE_FLAG_INIT;
static mtx_t process_mutex;
static bool process_mutex_ready;
static bool process_finalizing;
static PyThreadState *process_main;
static thrd_t process_owner;
static size_t process_contexts;
static const char callback_capsule[] = "sulfur.embed.callback";
static const char trace_capsule[] = "sulfur.embed.trace";

static PyObject *to_python(python_state *state, const sulfur_embed_value *value, size_t depth,
    sulfur_embed_value_budget *budget);
static PyObject *to_python_value(python_state *state, const sulfur_embed_value *value);
static sulfur_status from_python(python_state *state, PyObject *object, sulfur_embed_value *result, size_t depth,
    sulfur_embed_value_budget *budget);

static python_scope enter(python_state *state)
{
    PyThreadState *previous = PyThreadState_GetUnchecked();
    if (previous == state->thread) {
        return (python_scope){0};
    }
    if (previous != NULL) {
        (void)PyEval_SaveThread();
    }
    PyEval_AcquireThread(state->thread);
    return (python_scope){previous, true};
}

static void leave(python_state *state, python_scope scope)
{
    if (scope.attached) {
        PyEval_ReleaseThread(state->thread);
        if (scope.previous != NULL) {
            PyEval_AcquireThread(scope.previous);
        }
    }
}

static void release_reference(void *user)
{
    python_reference *reference = user;
    python_scope scope = enter(reference->state);
    Py_DECREF(reference->object);
    leave(reference->state, scope);
    free(reference);
}

static void release_imported_buffer(void *user)
{
    python_imported_buffer *buffer = user;
    python_scope scope = enter(buffer->state);
    PyBuffer_Release(&buffer->view);
    leave(buffer->state, scope);
    free(buffer);
}

static void delete_callback(PyObject *capsule)
{
    python_callback *binding = PyCapsule_GetPointer(capsule, callback_capsule);
    if (binding != NULL) {
        sulfur_embed_value_release(&binding->receiver);
        free(binding);
    }
}

static PyObject *call_native(PyObject *capsule, PyObject *args)
{
    python_callback *binding = PyCapsule_GetPointer(capsule, callback_capsule);
    if (binding == NULL) {
        return NULL;
    }
    python_state *state = binding->state;
    if (!sulfur_embed_context_is_owner(state->context) || state->transferring) {
        return PyErr_Format(PyExc_RuntimeError, "Sulfur callbacks require the embedding context's owner thread");
    }
    Py_ssize_t count = PyTuple_GET_SIZE(args);
    sulfur_embed_value local[8] = {0};
    sulfur_embed_value *values = count <= 8 ? local : calloc((size_t)count, sizeof(*values));
    if (values == NULL) {
        return PyErr_NoMemory();
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    Py_ssize_t used = 0;
    sulfur_embed_value_budget budget;
    sulfur_embed_value_budget_start(&budget, state->context);
    while (used < count && status == SULFUR_STATUS_SUCCESS) {
        status = from_python(state, PyTuple_GET_ITEM(args, used), &values[used], 0U, &budget);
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
    PyObject *returned = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_embed_value_budget_start(&budget, state->context);
        returned = to_python(state, &result, 0U, &budget);
    } else if (!PyErr_Occurred()) {
        PyErr_SetString(PyExc_RuntimeError, diagnostic.message[0] == '\0' ? "Native callback failed" : diagnostic.message);
    }
    sulfur_embed_value_release(&result);
    for (Py_ssize_t i = 0; i < used; ++i) {
        sulfur_embed_value_release(&values[i]);
    }
    if (values != local) {
        free(values);
    }
    return returned;
}

static PyObject *make_callback(python_state *state, sulfur_embed_native_function call, void *user,
    const sulfur_embed_value *receiver, const sulfur_embed_native_class *constructor)
{
    python_callback *binding = calloc(1U, sizeof(*binding));
    if (binding == NULL) {
        return PyErr_NoMemory();
    }
    binding->method = (PyMethodDef){.ml_name = "sulfur_native", .ml_meth = call_native, .ml_flags = METH_VARARGS};
    binding->state = state;
    binding->call = call;
    binding->user = user;
    binding->constructor = constructor;
    if (receiver != NULL && sulfur_embed_value_retain(receiver, &binding->receiver) != SULFUR_STATUS_SUCCESS) {
        free(binding);
        return PyErr_Format(PyExc_TypeError, "Native object requires retained ownership");
    }
    PyObject *capsule = PyCapsule_New(binding, callback_capsule, delete_callback);
    if (capsule == NULL) {
        sulfur_embed_value_release(&binding->receiver);
        free(binding);
        return NULL;
    }
    PyObject *function = PyCFunction_New(&binding->method, capsule);
    Py_DECREF(capsule);
    return function;
}

static void holder_destroy(PyObject *object)
{
    python_holder *holder = (python_holder *)object;
    sulfur_embed_value_release(&holder->value);
    PyTypeObject *type = Py_TYPE(object);
    type->tp_free(object);
    Py_DECREF(type);
}

static PyObject *object_attribute(PyObject *self, PyObject *name)
{
    python_holder *holder = (python_holder *)self;
    const sulfur_embed_native_class *type = holder->value.as.native_object.type;
    const char *attribute = PyUnicode_AsUTF8(name);
    if (attribute == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < type->method_count; ++i) {
        const sulfur_embed_native_method *method = &type->methods[i];
        if (strcmp(attribute, method->name) == 0) {
            return make_callback(holder->state, method->call, method->user, &holder->value, NULL);
        }
    }
    for (size_t i = 0; i < type->property_count; ++i) {
        const sulfur_embed_native_property *property = &type->properties[i];
        if (strcmp(attribute, property->name) == 0) {
            if (property->get == NULL) {
                return PyErr_Format(PyExc_AttributeError, "%s is write-only", attribute);
            }
            PyObject *getter = make_callback(holder->state, property->get, property->user, &holder->value, NULL);
            PyObject *value = getter == NULL ? NULL : PyObject_CallNoArgs(getter);
            Py_XDECREF(getter);
            return value;
        }
    }
    return PyObject_GenericGetAttr(self, name);
}

static int object_set_attribute(PyObject *self, PyObject *name, PyObject *value)
{
    python_holder *holder = (python_holder *)self;
    const sulfur_embed_native_class *type = holder->value.as.native_object.type;
    const char *attribute = PyUnicode_AsUTF8(name);
    if (attribute == NULL) {
        return -1;
    }
    for (size_t i = 0; i < type->property_count; ++i) {
        const sulfur_embed_native_property *property = &type->properties[i];
        if (strcmp(attribute, property->name) == 0) {
            if (property->set == NULL || value == NULL) {
                break;
            }
            PyObject *setter = make_callback(holder->state, property->set, property->user, &holder->value, NULL);
            PyObject *result = setter == NULL ? NULL : PyObject_CallOneArg(setter, value);
            Py_XDECREF(setter);
            if (result == NULL) {
                return -1;
            }
            Py_DECREF(result);
            return 0;
        }
    }
    PyErr_Format(PyExc_AttributeError, "%s is not a writable property", attribute);
    return -1;
}

static int get_buffer(PyObject *self, Py_buffer *view, int flags)
{
    python_holder *holder = (python_holder *)self;
    const sulfur_embed_buffer *buffer = &holder->value.as.buffer;
    unsigned char *start = buffer->data;
    Py_buffer provided = {
        .buf = start == NULL ? NULL : start + buffer->offset,
        .len = holder->length,
        .readonly = !buffer->writable,
        .itemsize = (Py_ssize_t)sulfur_embed_element_size(buffer->element),
        .format = holder->format,
        .ndim = (int)buffer->dimensions,
        .shape = holder->shape,
        .strides = holder->strides,
    };
    bool strided = (flags & PyBUF_STRIDES) == PyBUF_STRIDES;
    if (((flags & PyBUF_WRITABLE) != 0 && !buffer->writable) ||
        ((!strided || (flags & PyBUF_C_CONTIGUOUS) == PyBUF_C_CONTIGUOUS) &&
         !PyBuffer_IsContiguous(&provided, 'C')) ||
        ((flags & PyBUF_F_CONTIGUOUS) == PyBUF_F_CONTIGUOUS && !PyBuffer_IsContiguous(&provided, 'F')) ||
        ((flags & PyBUF_ANY_CONTIGUOUS) == PyBUF_ANY_CONTIGUOUS && !PyBuffer_IsContiguous(&provided, 'A'))) {
        PyErr_SetString(PyExc_BufferError, "Incompatible buffer layout or access");
        return -1;
    }
    provided.obj = Py_NewRef(self);
    if (!strided) {
        provided.strides = NULL;
    }
    if ((flags & PyBUF_FORMAT) == 0) {
        provided.format = NULL;
    }
    if ((flags & PyBUF_ND) == 0) {
        provided.ndim = 1;
        provided.shape = NULL;
    }
    *view = provided;
    return 0;
}

static PyObject *export_buffer(python_state *state, const sulfur_embed_value *value)
{
    static const char formats[] = "bBhHiIqQfd";
    const sulfur_embed_buffer *buffer = &value->as.buffer;
    if (sulfur_embed_buffer_validate(buffer) != SULFUR_STATUS_SUCCESS || value->owner == NULL) {
        return PyErr_Format(PyExc_BufferError, "A valid retained buffer is required");
    }
    python_imported_buffer *imported = sulfur_embed_value_owner_data(value, state->context, release_imported_buffer);
    if (imported != NULL) {
        return PyMemoryView_FromObject(imported->view.obj);
    }
    python_holder *holder = (python_holder *)PyType_GenericAlloc((PyTypeObject *)state->buffer_type, 0);
    if (holder == NULL) {
        return NULL;
    }
    if (sulfur_embed_value_retain(value, &holder->value) != SULFUR_STATUS_SUCCESS) {
        Py_DECREF(holder);
        return PyErr_NoMemory();
    }
    char order = buffer->byte_order == SULFUR_EMBED_NATIVE_ENDIAN ? '\0' :
        buffer->byte_order == SULFUR_EMBED_LITTLE_ENDIAN ? '<' : '>';
    holder->format[0] = order == '\0' ? formats[buffer->element] : order;
    holder->format[1] = order == '\0' ? '\0' : formats[buffer->element];
    size_t logical = sulfur_embed_element_size(buffer->element);
    for (size_t i = buffer->dimensions; i > 0U; --i) {
        size_t dimension = i - 1U;
        size_t count = buffer->shape[dimension];
        ptrdiff_t stride = buffer->strides == NULL ? 0 : buffer->strides[dimension];
        if (count > (size_t)PY_SSIZE_T_MAX || logical > (size_t)PY_SSIZE_T_MAX ||
            (count != 0U && logical > (size_t)PY_SSIZE_T_MAX / count) ||
            stride > PY_SSIZE_T_MAX || stride < PY_SSIZE_T_MIN) {
            Py_DECREF(holder);
            return PyErr_Format(PyExc_OverflowError, "Buffer dimensions exceed Python limits");
        }
        holder->shape[dimension] = (Py_ssize_t)count;
        holder->strides[dimension] = buffer->strides == NULL ? (Py_ssize_t)logical : (Py_ssize_t)stride;
        logical *= count;
    }
    holder->length = (Py_ssize_t)logical;
    PyObject *result = PyMemoryView_FromObject((PyObject *)holder);
    Py_DECREF(holder);
    return result;
}

typedef struct python_out_frame {
    const sulfur_embed_value *value;
    PyObject *collection;
    size_t index;
} python_out_frame;

static bool collection_kind(const sulfur_embed_value *value)
{
    return value->kind == SULFUR_EMBED_ARRAY || value->kind == SULFUR_EMBED_MAP;
}

static size_t collection_count(const sulfur_embed_value *value)
{
    return value->kind == SULFUR_EMBED_ARRAY ? value->as.array.count :
        value->kind == SULFUR_EMBED_MAP ? value->as.map.count : 0U;
}

static PyObject *charge_python(const sulfur_embed_value *value, size_t depth, sulfur_embed_value_budget *budget)
{
    const size_t bytes = value->kind == SULFUR_EMBED_STRING ? value->as.string.size :
        value->kind == SULFUR_EMBED_BYTES ? value->as.bytes.size : 0U;
    if (sulfur_embed_value_budget_charge(budget, depth, collection_count(value), bytes) != SULFUR_STATUS_SUCCESS) {
        return PyErr_Format(PyExc_OverflowError, "Value exceeds the context's value budget");
    }
    return Py_None;
}

/* Converts one value tree with an explicit stack, so nesting allowed by the budget does not consume the C stack.
 * Collections are created empty and filled as the walk reaches their items. */
static PyObject *to_python(python_state *state, const sulfur_embed_value *value, size_t depth,
    sulfur_embed_value_budget *budget)
{
    if (charge_python(value, depth, budget) == NULL) {
        return NULL;
    }
    PyObject *root = to_python_value(state, value);
    if (root == NULL || !collection_kind(value) || collection_count(value) == 0U) {
        return root;
    }
    python_out_frame inline_frames[16];
    python_out_frame *frames = inline_frames;
    size_t capacity = sizeof(inline_frames) / sizeof(*inline_frames), count = 1U;
    frames[0] = (python_out_frame){value, root, 0U};
    while (count != 0U) {
        python_out_frame *frame = &frames[count - 1U];
        const bool array = frame->value->kind == SULFUR_EMBED_ARRAY;
        if (frame->index == collection_count(frame->value)) {
            --count;
            continue;
        }
        const size_t index = frame->index++;
        const sulfur_embed_pair *pair = array ? NULL : &frame->value->as.map.items[index];
        const sulfur_embed_value *child = array ? &frame->value->as.array.items[index] : &pair->value;
        PyObject *item = charge_python(child, depth + count, budget) == NULL ? NULL : to_python_value(state, child);
        if (item == NULL) {
            break;
        }
        PyObject *collection = frame->collection;
        if (array) {
            PyList_SET_ITEM(collection, (Py_ssize_t)index, item);
        } else {
            PyObject *key = pair->key != NULL && pair->key_size <= (size_t)PY_SSIZE_T_MAX
                ? PyUnicode_DecodeUTF8(pair->key, (Py_ssize_t)pair->key_size, "strict") : NULL;
            const int status = key != NULL ? PyDict_SetItem(collection, key, item) : -1;
            Py_XDECREF(key);
            Py_DECREF(item);
            if (status < 0) {
                if (!PyErr_Occurred()) {
                    PyErr_SetString(PyExc_TypeError, "Invalid map key");
                }
                break;
            }
        }
        if (collection_kind(child) && collection_count(child) != 0U) {
            if (count == capacity && !sulfur_embed_value_frames_grow((void **)&frames, &capacity, sizeof(*frames),
                inline_frames)) {
                PyErr_NoMemory();
                break;
            }
            frames[count++] = (python_out_frame){child, item, 0U};
        }
    }
    if (frames != inline_frames) {
        free(frames);
    }
    if (count != 0U) {
        Py_DECREF(root);
        return NULL;
    }
    return root;
}

/* Converts a scalar, or creates the empty Python collection for an array or map. */
static PyObject *to_python_value(python_state *state, const sulfur_embed_value *value)
{
    switch (value->kind) {
    case SULFUR_EMBED_NULL:
        return Py_NewRef(Py_None);
    case SULFUR_EMBED_BOOL:
        return PyBool_FromLong(value->as.boolean);
    case SULFUR_EMBED_I64:
        return PyLong_FromLongLong(value->as.i64);
    case SULFUR_EMBED_U64:
        return PyLong_FromUnsignedLongLong(value->as.u64);
    case SULFUR_EMBED_F64:
        return PyFloat_FromDouble(value->as.f64);
    case SULFUR_EMBED_STRING:
        if (value->as.string.size <= (size_t)PY_SSIZE_T_MAX &&
            (value->as.string.size == 0U || value->as.string.data != NULL)) {
            return PyUnicode_DecodeUTF8(value->as.string.data == NULL ? "" : value->as.string.data,
                (Py_ssize_t)value->as.string.size, "strict");
        }
        break;
    case SULFUR_EMBED_BYTES:
        if (value->as.bytes.size <= (size_t)PY_SSIZE_T_MAX &&
            (value->as.bytes.size == 0U || value->as.bytes.data != NULL)) {
            return PyBytes_FromStringAndSize(value->as.bytes.data, (Py_ssize_t)value->as.bytes.size);
        }
        break;
    case SULFUR_EMBED_ARRAY:
    case SULFUR_EMBED_MAP: {
        bool array = value->kind == SULFUR_EMBED_ARRAY;
        size_t count = array ? value->as.array.count : value->as.map.count;
        if (count > (size_t)PY_SSIZE_T_MAX || (count != 0U &&
            (array ? value->as.array.items == NULL : value->as.map.items == NULL))) {
            break;
        }
        return array ? PyList_New((Py_ssize_t)count) : PyDict_New();
    }
    case SULFUR_EMBED_BUFFER:
        return export_buffer(state, value);
    case SULFUR_EMBED_NATIVE_OBJECT: {
        if (value->as.native_object.type == NULL) {
            break;
        }
        python_holder *object = (python_holder *)PyType_GenericAlloc((PyTypeObject *)state->object_type, 0);
        if (object == NULL) {
            return NULL;
        }
        object->state = state;
        if (sulfur_embed_value_retain(value, &object->value) != SULFUR_STATUS_SUCCESS) {
            Py_DECREF(object);
            return PyErr_Format(PyExc_TypeError, "Native object requires retained ownership");
        }
        return (PyObject *)object;
    }
    case SULFUR_EMBED_RUNTIME_OBJECT:
    case SULFUR_EMBED_CALLABLE:
        if (value->as.runtime_object.context == state->context && value->as.runtime_object.object != NULL) {
            python_reference *reference = value->as.runtime_object.object;
            return Py_NewRef(reference->object);
        }
        break;
    }
    return PyErr_Format(PyExc_TypeError, "Value cannot be converted into this Python context");
}

static sulfur_status import_buffer(python_state *state, PyObject *object, sulfur_embed_value *result)
{
    python_imported_buffer *owned = calloc(1U, sizeof(*owned));
    if (owned == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    owned->state = state;
    Py_buffer *view = &owned->view;
    if (PyObject_GetBuffer(object, view, PyBUF_FULL_RO) < 0) {
        free(owned);
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_status status = SULFUR_STATUS_UNSUPPORTED;
    if (view->ndim < 0 || view->ndim > (int)SULFUR_EMBED_MAX_DIMENSIONS || view->len < 0 ||
        view->itemsize <= 0 || (view->ndim > 0 && (view->shape == NULL || view->strides == NULL))) {
        goto failure;
    }
    const char *format = view->format == NULL ? "B" : view->format;
    sulfur_embed_byte_order order = SULFUR_EMBED_NATIVE_ENDIAN;
    switch (*format) {
    case '<':
        order = SULFUR_EMBED_LITTLE_ENDIAN;
        ++format;
        break;
    case '>':
    case '!':
        order = SULFUR_EMBED_BIG_ENDIAN;
        ++format;
        break;
    case '@':
    case '=':
        ++format;
        break;
    }
    if (*format == '\0' || format[1] != '\0') {
        goto failure;
    }
    const char *formats = "bBhHiIqQfd";
    const char *found = strchr(formats, *format);
    sulfur_embed_element element;
    if (found != NULL) {
        element = (sulfur_embed_element)(found - formats);
    } else if (*format == 'l' || *format == 'L') {
        if (view->itemsize == 4) {
            element = *format == 'l' ? SULFUR_EMBED_I32_ELEMENT : SULFUR_EMBED_U32_ELEMENT;
        } else {
            element = *format == 'l' ? SULFUR_EMBED_I64_ELEMENT : SULFUR_EMBED_U64_ELEMENT;
        }
    } else {
        goto failure;
    }
    if (sulfur_embed_element_size(element) != (size_t)view->itemsize) {
        goto failure;
    }
    size_t below = 0U;
    size_t above = view->len == 0 ? 0U : (size_t)view->itemsize;
    for (int i = 0; i < view->ndim; ++i) {
        if ((view->suboffsets != NULL && view->suboffsets[i] >= 0) || view->shape[i] < 0 ||
            view->strides[i] < PTRDIFF_MIN || view->strides[i] > PTRDIFF_MAX) {
            goto failure;
        }
        owned->shape[i] = (size_t)view->shape[i];
        ptrdiff_t stride = (ptrdiff_t)view->strides[i];
        owned->strides[i] = stride;
        if (view->len != 0 && owned->shape[i] > 1U) {
            size_t magnitude = stride < 0 ? (size_t)(-(stride + 1)) + 1U : (size_t)stride;
            size_t *extent = stride < 0 ? &below : &above;
            if (magnitude != 0U && owned->shape[i] - 1U > (SIZE_MAX - *extent) / magnitude) {
                status = SULFUR_STATUS_INVALID_RANGE;
                goto failure;
            }
            *extent += (owned->shape[i] - 1U) * magnitude;
        }
    }
    if (below > SIZE_MAX - above || (view->buf == NULL && above != 0U) || below > PTRDIFF_MAX) {
        status = SULFUR_STATUS_INVALID_RANGE;
        goto failure;
    }
    sulfur_embed_value value = {
        .kind = SULFUR_EMBED_BUFFER,
        .as.buffer = {
            .data = view->buf == NULL ? NULL : (uint8_t *)view->buf - below,
            .size = below + above, .offset = below, .element = element, .byte_order = order,
            .dimensions = (size_t)view->ndim, .shape = owned->shape, .strides = owned->strides,
            .writable = !view->readonly,
        },
    };
    status = sulfur_embed_buffer_validate(&value.as.buffer);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_embed_value_own_context(state->context, &value, release_imported_buffer, owned);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *result = value;
        return status;
    }

failure:
    PyBuffer_Release(view);
    free(owned);
    return status;
}

typedef struct python_in_frame {
    PyObject *collection;
    sulfur_embed_value *items, *result;
    sulfur_embed_pair *pairs;
    Py_ssize_t count, index;
    bool map;
} python_in_frame;

static sulfur_status from_python_value(python_state *state, PyObject *object, sulfur_embed_value *result,
    size_t depth, sulfur_embed_value_budget *budget, python_in_frame *frame);

static void close_import(python_in_frame *frame)
{
    for (Py_ssize_t i = 0; i < frame->index; ++i) {
        sulfur_embed_value_release(frame->map ? &frame->pairs[i].value : &frame->items[i]);
    }
    free(frame->pairs);
    free(frame->items);
    Py_DECREF(frame->collection);
}

/* Opens a list, tuple or dict for import: charges and allocates its slots and snapshots its items. */
static sulfur_status open_import(PyObject *object, bool map, sulfur_embed_value *result,
    sulfur_embed_value_budget *budget, python_in_frame *frame)
{
    const Py_ssize_t length = PyObject_Length(object);
    if (length < 0) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    sulfur_status charged = sulfur_embed_value_budget_items(budget, (size_t)length,
        map ? sizeof(sulfur_embed_pair) : sizeof(sulfur_embed_value));
    if (charged != SULFUR_STATUS_SUCCESS) {
        return charged;
    }
    PyObject *collection = map ? PyDict_Items(object) : PySequence_Tuple(object);
    if (collection == NULL) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    Py_ssize_t count = map ? PyList_GET_SIZE(collection) : PyTuple_GET_SIZE(collection);
    if (count != length) {
        Py_DECREF(collection);
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    *frame = (python_in_frame){.collection = collection, .result = result, .count = count, .map = map};
    if (map) {
        frame->pairs = calloc(count == 0 ? 1U : (size_t)count, sizeof(*frame->pairs));
    } else {
        frame->items = calloc(count == 0 ? 1U : (size_t)count, sizeof(*frame->items));
    }
    if (map ? frame->pairs == NULL : frame->items == NULL) {
        Py_DECREF(collection);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    return SULFUR_STATUS_SUCCESS;
}

/* Converts a Python object tree with an explicit stack of open collections. Each collection is copied into its
 * owned value once all of its items are converted. */
static sulfur_status from_python(python_state *state, PyObject *object, sulfur_embed_value *result, size_t depth,
    sulfur_embed_value_budget *budget)
{
    python_in_frame inline_frames[16];
    python_in_frame *frames = inline_frames;
    size_t capacity = sizeof(inline_frames) / sizeof(*inline_frames), count = 0U;
    frames[0].collection = NULL;
    sulfur_status status = from_python_value(state, object, result, depth, budget, &frames[0]);
    count = status == SULFUR_STATUS_SUCCESS && frames[0].collection != NULL ? 1U : 0U;
    while (count != 0U && status == SULFUR_STATUS_SUCCESS) {
        python_in_frame *frame = &frames[count - 1U];
        if (frame->index == frame->count) {
            const sulfur_embed_value value = frame->map
                ? (sulfur_embed_value){.kind = SULFUR_EMBED_MAP, .as.map = {frame->pairs, (size_t)frame->count}}
                : (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY, .as.array = {frame->items, (size_t)frame->count}};
            status = sulfur_embed_value_retain(&value, frame->result);
            close_import(frame);
            --count;
            continue;
        }
        const Py_ssize_t index = frame->index++;
        PyObject *item = frame->map ? PyList_GET_ITEM(frame->collection, index) :
            PyTuple_GET_ITEM(frame->collection, index);
        if (frame->map) {
            PyObject *key = PyTuple_GET_ITEM(item, 0);
            if (!PyUnicode_Check(key)) {
                status = SULFUR_STATUS_UNSUPPORTED;
                break;
            }
            Py_ssize_t size = 0;
            frame->pairs[index].key = PyUnicode_AsUTF8AndSize(key, &size);
            if (frame->pairs[index].key == NULL) {
                status = SULFUR_STATUS_INVALID_PROGRAM;
                break;
            }
            frame->pairs[index].key_size = (size_t)size;
            status = sulfur_embed_value_budget_bytes(budget, (size_t)size + 1U);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
            item = PyTuple_GET_ITEM(item, 1);
        }
        if (count == capacity && !sulfur_embed_value_frames_grow((void **)&frames, &capacity, sizeof(*frames),
            inline_frames)) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
            break;
        }
        frame = &frames[count - 1U];
        frames[count].collection = NULL;
        status = from_python_value(state, item, frame->map ? &frame->pairs[index].value : &frame->items[index],
            depth + count, budget, &frames[count]);
        if (status == SULFUR_STATUS_SUCCESS && frames[count].collection != NULL) {
            ++count;
        }
    }
    while (count != 0U) {
        close_import(&frames[--count]);
    }
    if (frames != inline_frames) {
        free(frames);
    }
    return status;
}

/* Converts a scalar or opaque object into result, or opens frame for a list, tuple or dict. */
static sulfur_status from_python_value(python_state *state, PyObject *object, sulfur_embed_value *result,
    size_t depth, sulfur_embed_value_budget *budget, python_in_frame *frame)
{
    if (object == NULL) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    const sulfur_status charged = sulfur_embed_value_budget_charge(budget, depth, 0U, 0U);
    if (charged != SULFUR_STATUS_SUCCESS) {
        return charged;
    }
    if (object == Py_None) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (PyBool_Check(object)) {
        *result = (sulfur_embed_value){.kind = SULFUR_EMBED_BOOL, .as.boolean = object == Py_True};
        return SULFUR_STATUS_SUCCESS;
    }
    if (PyLong_Check(object)) {
        int overflow = 0;
        long long signed_value = PyLong_AsLongLongAndOverflow(object, &overflow);
        if (PyErr_Occurred()) {
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
        if (overflow == 0) {
            *result = (sulfur_embed_value){.kind = SULFUR_EMBED_I64, .as.i64 = signed_value};
            return SULFUR_STATUS_SUCCESS;
        }
        if (overflow > 0) {
            unsigned long long unsigned_value = PyLong_AsUnsignedLongLong(object);
            if (!PyErr_Occurred()) {
                *result = (sulfur_embed_value){.kind = SULFUR_EMBED_U64, .as.u64 = unsigned_value};
                return SULFUR_STATUS_SUCCESS;
            }
        }
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (PyFloat_Check(object)) {
        *result = (sulfur_embed_value){.kind = SULFUR_EMBED_F64, .as.f64 = PyFloat_AS_DOUBLE(object)};
        return SULFUR_STATUS_SUCCESS;
    }
    if (PyUnicode_Check(object)) {
        Py_ssize_t size = 0;
        const char *data = PyUnicode_AsUTF8AndSize(object, &size);
        const sulfur_embed_value value = {.kind = SULFUR_EMBED_STRING, .as.string = {data, (size_t)size}};
        if (data == NULL) {
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
        const sulfur_status status = sulfur_embed_value_budget_bytes(budget, (size_t)size + 1U);
        return status == SULFUR_STATUS_SUCCESS ? sulfur_embed_value_retain(&value, result) : status;
    }
    if (PyBytes_Check(object)) {
        const sulfur_embed_value value = {
            .kind = SULFUR_EMBED_BYTES, .as.bytes = {PyBytes_AS_STRING(object), (size_t)PyBytes_GET_SIZE(object)},
        };
        const sulfur_status status = sulfur_embed_value_budget_bytes(budget, value.as.bytes.size);
        return status == SULFUR_STATUS_SUCCESS ? sulfur_embed_value_retain(&value, result) : status;
    }
    if (PyList_CheckExact(object) || PyTuple_CheckExact(object) || PyDict_CheckExact(object)) {
        return open_import(object, PyDict_CheckExact(object), result, budget, frame);
    }
    if (Py_TYPE(object) == (PyTypeObject *)state->object_type) {
        return sulfur_embed_value_retain(&((python_holder *)object)->value, result);
    }
    if (PyObject_CheckBuffer(object)) {
        return import_buffer(state, object, result);
    }
    python_reference *reference = malloc(sizeof(*reference));
    if (reference == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *reference = (python_reference){state, Py_NewRef(object)};
    sulfur_status status = sulfur_embed_value_runtime_object(state->context,
        PyCallable_Check(object) ? SULFUR_EMBED_CALLABLE : SULFUR_EMBED_RUNTIME_OBJECT,
        reference, release_reference, reference, result);
    if (status != SULFUR_STATUS_SUCCESS) {
        release_reference(reference);
    }
    return status;
}

static void initialize_mutex(void)
{
    process_mutex_ready = mtx_init(&process_mutex, mtx_plain) == thrd_success;
}

static const char *python_platlibdir(const char *home)
{
#ifdef _WIN32
    char encodings[MAX_PATH];
    const int length = snprintf(encodings, sizeof(encodings), "%s/Lib/encodings/__init__.py", home);
    return length > 0 && (size_t)length < sizeof(encodings) && _access(encodings, 4) == 0 ? "DLLs" : NULL;
#else
    static const char *const directories[] = {"lib", "lib64"};
    char encodings[PATH_MAX];
#ifdef Py_GIL_DISABLED
    const char abi[] = "t";
#else
    const char abi[] = "";
#endif
    for (size_t i = 0; i < sizeof(directories) / sizeof(*directories); ++i) {
        const int length = snprintf(encodings, sizeof(encodings), "%s/%s/python%d.%d%s/encodings/__init__.py",
            home, directories[i], PY_MAJOR_VERSION, PY_MINOR_VERSION, abi);
        if (length > 0 && (size_t)length < sizeof(encodings) && access(encodings, R_OK) == 0) {
            return directories[i];
        }
    }
    return NULL;
#endif
}

static char *discover_python_home(void)
{
#ifdef _WIN32
    char path[MAX_PATH];
    const DWORD length = GetModuleFileNameA(NULL, path, sizeof(path));
    if (!length || length >= sizeof(path)) return NULL;
    char *separator = strrchr(path, '\\');
    if (separator) {
        *separator = '\0';
        if (python_platlibdir(path)) return _strdup(path);
        *separator = '\\';
    }
    char manifest[MAX_PATH];
    const int count = snprintf(manifest, sizeof(manifest), "%s.runfiles_manifest", path);
    if (count < 0 || (size_t)count >= sizeof(manifest)) return NULL;
    FILE *file = fopen(manifest, "r");
    if (!file) return NULL;
    char line[4096];
    char *home = NULL;
    while (fgets(line, sizeof(line), file)) {
        char *entry = strstr(line, "+windows_cpython/Lib/encodings/__init__.py ");
        if (!entry) continue;
        char *directory = strchr(entry, ' ') + 1;
        char *end = strstr(directory, "/Lib/encodings/__init__.py");
        if (end) {
            *end = '\0';
            home = _strdup(directory);
            break;
        }
    }
    fclose(file);
    return home;
#else
    void (*initialize)(void) = Py_Initialize;
    void *address;
    static_assert(sizeof(address) == sizeof(initialize));
    memcpy(&address, &initialize, sizeof(address));
    Dl_info library;
    if (dladdr(address, &library) == 0) {
        return NULL;
    }
    char *path = realpath(library.dli_fname, NULL);
    if (path == NULL) {
        return NULL;
    }
    for (unsigned i = 0; i < 4; ++i) {
        char *end = strrchr(path, '/');
        if (end == NULL || end == path) {
            break;
        }
        *end = '\0';
        if (python_platlibdir(path) != NULL) {
            return path;
        }
    }
    free(path);
    return NULL;
#endif
}

static sulfur_status initialize_process(python_state *state, sulfur_embed_diagnostic *diagnostic)
{
    call_once(&process_once, initialize_mutex);
    if (!process_mutex_ready || mtx_lock(&process_mutex) != thrd_success) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sulfur_status result = SULFUR_STATUS_SUCCESS;
    if (process_finalizing || process_contexts == SIZE_MAX) {
        mtx_unlock(&process_mutex);
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (!Py_IsInitialized()) {
        const char *home = state->python_config.home;
        if (home == NULL) {
            home = getenv("SULFUR_PYTHON_HOME");
        }
        char *detected = home == NULL ? discover_python_home() : NULL;
        if (home == NULL) {
            home = detected;
        }
        const char *platlibdir = home != NULL ? python_platlibdir(home) : NULL;
        PyConfig config;
        PyConfig_InitIsolatedConfig(&config);
        config.install_signal_handlers = 0;
        config.write_bytecode = 0;
        if (state->python_config.skip_site) {
            config.site_import = 0;
        }
        PyStatus status = platlibdir != NULL ? PyConfig_SetBytesString(&config, &config.home, home) :
            PyStatus_Error("Cannot locate the compatible CPython standard library. Set SULFUR_PYTHON_HOME or adapter home.");
        if (!PyStatus_Exception(status)) {
            status = PyConfig_SetBytesString(&config, &config.platlibdir, platlibdir);
        }
        if (!PyStatus_Exception(status)) {
            status = Py_InitializeFromConfig(&config);
        }
        if (PyStatus_Exception(status)) {
            snprintf(diagnostic->message, sizeof(diagnostic->message), "%s",
                status.err_msg == NULL ? "Could not initialize CPython" : status.err_msg);
            diagnostic->kind = SULFUR_EMBED_ERROR_RUNTIME;
            result = SULFUR_STATUS_INITIALIZATION_FAILED;
        } else {
            process_main = PyEval_SaveThread();
            process_owner = thrd_current();
        }
        PyConfig_Clear(&config);
        free(detected);
    }
    if (result == SULFUR_STATUS_SUCCESS) {
        ++process_contexts;
    }
    mtx_unlock(&process_mutex);
    return result;
}

sulfur_status sulfur_embed_python_finalize(void)
{
    call_once(&process_once, initialize_mutex);
    if (!process_mutex_ready || mtx_lock(&process_mutex) != thrd_success) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (process_finalizing || process_contexts != 0U) {
        mtx_unlock(&process_mutex);
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    PyThreadState *main = process_main;
    if (main == NULL) {
        mtx_unlock(&process_mutex);
        return SULFUR_STATUS_UNSUPPORTED;
    }
    PyThreadState *previous = PyThreadState_GetUnchecked();
    if (!thrd_equal(process_owner, thrd_current()) || (previous != NULL && previous != main)) {
        mtx_unlock(&process_mutex);
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    process_finalizing = true;
    process_main = NULL;
    mtx_unlock(&process_mutex);
    if (previous == NULL) {
        PyEval_AcquireThread(main);
    }
    int status = Py_FinalizeEx();
    mtx_lock(&process_mutex);
    process_finalizing = false;
    mtx_unlock(&process_mutex);
    return status == 0 ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_TRANSFER_FAILED;
}

static int trace(PyObject *capsule, PyFrameObject *frame, int what, PyObject *argument)
{
    (void)frame;
    (void)what;
    (void)argument;
    python_state *state = PyCapsule_GetPointer(capsule, trace_capsule);
    if (state == NULL) {
        return -1;
    }
    if (atomic_exchange(&state->interrupted, false)) {
        state->stopped = SULFUR_EMBED_ERROR_INTERRUPTED;
        PyErr_SetString(PyExc_KeyboardInterrupt, "Embedded Python execution interrupted");
        return -1;
    }
    if (state->config.time_limit_ns != 0U &&
        sulfur_embed_monotonic_ns() - state->started >= state->config.time_limit_ns) {
        state->stopped = SULFUR_EMBED_ERROR_TIME_LIMIT;
        PyErr_SetString(PyExc_TimeoutError, "Embedded Python execution time limit exceeded");
        return -1;
    }
    return 0;
}

static void report(python_state *state, sulfur_status status, sulfur_embed_diagnostic *diagnostic)
{
    PyObject *exception = PyErr_GetRaisedException();
    diagnostic->kind = state->stopped != SULFUR_EMBED_ERROR_NONE ? state->stopped :
        exception != NULL ? SULFUR_EMBED_ERROR_RUNTIME : SULFUR_EMBED_ERROR_CONVERSION;
    if (exception != NULL) {
        PyObject *message = PyObject_Str(exception);
        const char *description = message == NULL ? NULL : PyUnicode_AsUTF8(message);
        snprintf(diagnostic->message, sizeof(diagnostic->message), "%s: %s",
            Py_TYPE(exception)->tp_name, description == NULL ? "" : description);
        Py_XDECREF(message);
        PyErr_Clear();
        PyObject *traceback = PyImport_ImportModule("traceback");
        if (traceback != NULL) {
            PyObject *format = PyObject_GetAttrString(traceback, "format_exception");
            PyObject *lines = format == NULL ? NULL : PyObject_CallOneArg(format, exception);
            PyObject *separator = lines == NULL ? NULL : PyUnicode_FromString("");
            PyObject *joined = separator == NULL ? NULL : PyUnicode_Join(separator, lines);
            const char *detail = joined == NULL ? NULL : PyUnicode_AsUTF8(joined);
            if (detail != NULL) {
                snprintf(diagnostic->detail, sizeof(diagnostic->detail), "%s", detail);
            }
            Py_XDECREF(joined);
            Py_XDECREF(separator);
            Py_XDECREF(lines);
            Py_XDECREF(format);
            Py_DECREF(traceback);
        }
        Py_DECREF(exception);
        PyErr_Clear();
    } else {
        snprintf(diagnostic->message, sizeof(diagnostic->message), "CPython operation failed (%d)", status);
    }
}

static sulfur_status create(sulfur_embed_context *context, const sulfur_embed_configuration *config,
                             void **state, sulfur_embed_diagnostic *diagnostic)
{
    (void)diagnostic;
    python_state *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->context = context;
    created->config = *config;
    if (config->adapter_config != NULL) {
        created->python_config = *(const sulfur_embed_python_configuration *)config->adapter_config;
    }
    atomic_init(&created->interrupted, false);
    *state = created;
    return SULFUR_STATUS_SUCCESS;
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
static PyType_Slot buffer_slots[] = {
    {Py_tp_dealloc, holder_destroy},
    {Py_bf_getbuffer, get_buffer},
    {0, NULL},
};
static PyType_Slot object_slots[] = {
    {Py_tp_dealloc, holder_destroy},
    {Py_tp_getattro, object_attribute},
    {Py_tp_setattro, object_set_attribute},
    {0, NULL},
};
#pragma GCC diagnostic pop

static void end_interpreter(python_state *state)
{
    Py_CLEAR(state->trace_capsule);
    Py_CLEAR(state->object_type);
    Py_CLEAR(state->buffer_type);
    Py_CLEAR(state->globals);
    Py_CLEAR(state->host_names);
    Py_EndInterpreter(state->thread);
    state->thread = NULL;
    state->interpreter = NULL;
}

static sulfur_status initialize(void *user, sulfur_embed_diagnostic *diagnostic)
{
    python_state *state = user;
    sulfur_status status = initialize_process(state, diagnostic);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    PyThreadState *previous = PyThreadState_GetUnchecked();
    bool need_main = previous == NULL;
    PyGILState_STATE gil = PyGILState_UNLOCKED;
    if (need_main) {
        gil = PyGILState_Ensure();
        previous = PyThreadState_Get();
    }
    PyInterpreterConfig config = {
        .use_main_obmalloc = 0, .allow_fork = 0, .allow_exec = 0,
        .allow_threads = state->python_config.allow_threads, .allow_daemon_threads = 0,
        .check_multi_interp_extensions = 1, .gil = PyInterpreterConfig_OWN_GIL,
    };
    PyStatus created = Py_NewInterpreterFromConfig(&state->thread, &config);
    if (PyStatus_Exception(created)) {
        diagnostic->kind = SULFUR_EMBED_ERROR_RUNTIME;
        snprintf(diagnostic->message, sizeof(diagnostic->message), "%s",
            created.err_msg == NULL ? "Could not create a CPython subinterpreter" : created.err_msg);
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    } else {
        state->interpreter = PyThreadState_GetInterpreter(state->thread);
        PyType_Spec buffer = {
            .name = "sulfur.Buffer", .basicsize = sizeof(python_holder),
            .flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_DISALLOW_INSTANTIATION, .slots = buffer_slots,
        };
        PyType_Spec object = {
            .name = "sulfur.NativeObject", .basicsize = sizeof(python_holder),
            .flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_DISALLOW_INSTANTIATION, .slots = object_slots,
        };
        PyObject *main = PyImport_AddModuleRef("__main__");
        if (main != NULL) {
            state->globals = Py_NewRef(PyModule_GetDict(main));
            state->host_names = PySet_New(NULL);
            state->buffer_type = state->host_names != NULL ? PyType_FromSpec(&buffer) : NULL;
            if (state->buffer_type != NULL) {
                state->object_type = PyType_FromSpec(&object);
            }
            if (state->object_type != NULL) {
                state->trace_capsule = PyCapsule_New(state, trace_capsule, NULL);
            }
            Py_DECREF(main);
        }
        if (state->trace_capsule == NULL) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
            report(state, status, diagnostic);
            end_interpreter(state);
        } else {
            PyEval_ReleaseThread(state->thread);
        }
    }
    if (PyThreadState_GetUnchecked() == NULL) {
        PyEval_AcquireThread(previous);
    }
    if (need_main) {
        PyGILState_Release(gil);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        mtx_lock(&process_mutex);
        --process_contexts;
        mtx_unlock(&process_mutex);
    }
    return status;
}

static void destroy(void *user)
{
    python_state *state = user;
    if (state != NULL && state->thread != NULL) {
        python_scope scope = enter(state);
        end_interpreter(state);
        if (scope.previous != NULL) {
            PyEval_AcquireThread(scope.previous);
        }
        mtx_lock(&process_mutex);
        --process_contexts;
        mtx_unlock(&process_mutex);
    }
    free(state);
}

static void interrupt(void *user)
{
    python_state *state = user;
    atomic_store(&state->interrupted, true);
}

static void *native(void *user)
{
    return ((python_state *)user)->thread;
}

static PyObject *lookup(python_state *state, const char *name)
{
    const char *dot = strchr(name, '.');
    PyObject *key = PyUnicode_FromStringAndSize(name, dot == NULL ?
        (Py_ssize_t)strlen(name) : (Py_ssize_t)(dot - name));
    PyObject *object = NULL;
    int found = key == NULL ? -1 : PyDict_GetItemRef(state->globals, key, &object);
    Py_XDECREF(key);
    if (found <= 0) {
        if (found == 0) {
            PyErr_Format(PyExc_NameError, "%s is not defined", name);
        }
        return NULL;
    }
    while (dot != NULL) {
        name = dot + 1;
        dot = strchr(name, '.');
        key = PyUnicode_FromStringAndSize(name, dot == NULL ?
            (Py_ssize_t)strlen(name) : (Py_ssize_t)(dot - name));
        PyObject *property = key == NULL ? NULL : PyObject_GetAttr(object, key);
        Py_XDECREF(key);
        Py_DECREF(object);
        if (property == NULL) {
            return NULL;
        }
        object = property;
    }
    return object;
}

static PyObject *call(python_state *state, const sulfur_embed_request *request)
{
    if (request->as.call.count > (size_t)PY_SSIZE_T_MAX ||
        request->as.call.count > SIZE_MAX / sizeof(PyObject *)) {
        return PyErr_Format(PyExc_OverflowError, "Too many arguments");
    }
    sulfur_embed_value_budget budget;
    sulfur_embed_value_budget_start(&budget, state->context);
    PyObject *function = request->as.call.callable == NULL ? lookup(state, request->as.call.name) :
        to_python(state, request->as.call.callable, 0U, &budget);
    if (function == NULL) {
        return NULL;
    }
    PyObject *local[8];
    PyObject **args = request->as.call.count <= 8U ? local :
        malloc(request->as.call.count * sizeof(*args));
    PyObject *result = NULL;
    size_t used = 0U;
    if (args == NULL) {
        PyErr_NoMemory();
    } else {
        for (; used < request->as.call.count; ++used) {
            args[used] = to_python(state, &request->as.call.arguments[used], 0U, &budget);
            if (args[used] == NULL) {
                break;
            }
        }
        if (used == request->as.call.count) {
            result = PyObject_Vectorcall(function, args, used, NULL);
        }
        for (size_t i = 0U; i < used; ++i) {
            Py_DECREF(args[i]);
        }
    }
    if (args != local) {
        free(args);
    }
    Py_DECREF(function);
    return result;
}

static PyObject *compile(const char *source, size_t size, const char *filename, bool expression)
{
    if (size != 0U && memchr(source, '\0', size) != NULL) {
        return PyErr_Format(PyExc_SyntaxError, "Source contains a null byte");
    }
    char *terminated = sulfur_embed_copy_source(source, size);
    if (terminated == NULL) {
        return PyErr_NoMemory();
    }
    PyObject *code = Py_CompileString(terminated, filename == NULL ? "<embedded>" : filename,
                                      expression ? Py_eval_input : Py_file_input);
    free(terminated);
    return code;
}

/*
 * Lists the script's own module-level variables: names that hold data rather than modules,
 * functions, classes or other callables, excluding dunder names and host bindings.
 */
static PyObject *list_variables(python_state *state)
{
    PyObject *names = PyList_New(0);
    PyObject *key, *value;
    Py_ssize_t position = 0;
    while (names != NULL && PyDict_Next(state->globals, &position, &key, &value)) {
        if (!PyUnicode_Check(key) || PyUnicode_GetLength(key) == 0) continue;
        if (PyUnicode_READ_CHAR(key, 0) == '_' && PyUnicode_GetLength(key) > 1 && PyUnicode_READ_CHAR(key, 1) == '_') {
            continue;
        }
        const int host = PySet_Contains(state->host_names, key);
        if (host < 0) {
            Py_CLEAR(names);
            break;
        }
        if (host != 0 || PyModule_Check(value) || PyCallable_Check(value)) continue;
        if (PyList_Append(names, key) < 0) Py_CLEAR(names);
    }
    return names;
}

static PyObject *bind(python_state *state, const sulfur_embed_binding *bindings, size_t count)
{
    for (size_t i = 0U; i < count; ++i) {
        const sulfur_embed_binding *binding = &bindings[i];
        PyObject *space = state->globals;
        PyObject *module = NULL;
        if (binding->space != NULL) {
            int found = PyDict_GetItemStringRef(state->globals, binding->space, &module);
            if (found < 0) {
                return NULL;
            }
            if (found == 0) {
                module = PyModule_New(binding->space);
                if (module == NULL || PyDict_SetItemString(state->globals, binding->space, module) < 0 ||
                    PyDict_SetItemString(PyImport_GetModuleDict(), binding->space, module) < 0) {
                    Py_XDECREF(module);
                    return NULL;
                }
            } else if (!PyModule_Check(module)) {
                Py_DECREF(module);
                return PyErr_Format(PyExc_TypeError, "Native namespace %s is already in use", binding->space);
            }
            space = PyModule_GetDict(module);
        }
        PyObject *value;
        if (binding->kind == SULFUR_EMBED_BIND_FUNCTION) {
            value = make_callback(state, binding->as.function.call, binding->as.function.user, NULL, NULL);
        } else if (binding->kind == SULFUR_EMBED_BIND_CLASS) {
            const sulfur_embed_native_class *type = binding->as.native_class;
            value = make_callback(state, type->construct, type->user, NULL, type);
        } else {
            sulfur_embed_value_budget budget;
            sulfur_embed_value_budget_start(&budget, state->context);
            value = to_python(state, &binding->as.constant, 0U, &budget);
        }
        int status = value == NULL ? -1 : PyDict_SetItemString(space, binding->name, value);
        if (status == 0) {
            PyObject *name = PyUnicode_FromString(binding->space != NULL ? binding->space : binding->name);
            status = name == NULL ? -1 : PySet_Add(state->host_names, name);
            Py_XDECREF(name);
        }
        Py_XDECREF(value);
        Py_XDECREF(module);
        if (status < 0) {
            return NULL;
        }
    }
    return Py_NewRef(Py_None);
}

static sulfur_status execute(void *user, const sulfur_embed_request *request,
    sulfur_embed_value *result, sulfur_embed_diagnostic *diagnostic)
{
    python_state *state = user;
    python_scope scope = enter(state);
    bool outer = state->depth++ == 0U;
    if (outer) {
        state->started = sulfur_embed_monotonic_ns();
        state->stopped = SULFUR_EMBED_ERROR_NONE;
        PyEval_SetTrace(trace, state->trace_capsule);
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    PyObject *value = NULL;
    PyObject *code = NULL;
    switch (request->operation) {
    case SULFUR_EMBED_EVALUATE:
        code = compile(request->as.evaluate.source, request->as.evaluate.size,
                       request->as.evaluate.filename, request->as.evaluate.expression);
        break;
    case SULFUR_EMBED_LOAD_SOURCE_FILE: {
        char *source = NULL;
        size_t size = 0U;
        status = sulfur_embed_read_source(request->as.file.path, &source, &size, diagnostic);
        if (status == SULFUR_STATUS_SUCCESS) {
            code = compile(source, size, request->as.file.path, false);
            free(source);
        }
        break;
    }
    case SULFUR_EMBED_LOAD_MODULE:
        if (request->as.module.source == NULL) {
            value = PyImport_ImportModule(request->as.module.name);
        } else {
            PyObject *module_code = compile(request->as.module.source, request->as.module.size,
                                            request->as.module.name, false);
            if (module_code != NULL) {
                value = PyImport_ExecCodeModule(request->as.module.name, module_code);
                Py_DECREF(module_code);
            }
        }
        if (value != NULL && PyDict_SetItemString(state->globals, request->as.module.name, value) < 0) {
            Py_CLEAR(value);
        }
        break;
    case SULFUR_EMBED_LOAD_ARTIFACT:
        if (request->as.artifact.size <= (size_t)PY_SSIZE_T_MAX) {
            code = PyMarshal_ReadObjectFromString(request->as.artifact.data, (Py_ssize_t)request->as.artifact.size);
            if (code != NULL && !PyCode_Check(code)) {
                Py_CLEAR(code);
                PyErr_SetString(PyExc_TypeError, "Expected a marshalled CPython code object");
            }
        } else {
            status = SULFUR_STATUS_INVALID_RANGE;
        }
        break;
    case SULFUR_EMBED_CALL:
        value = call(state, request);
        break;
    case SULFUR_EMBED_REGISTER_BINDINGS:
        value = bind(state, request->as.bind.bindings, request->as.bind.count);
        break;
    case SULFUR_EMBED_READ:
        value = lookup(state, request->as.variable.name);
        break;
    case SULFUR_EMBED_WRITE: {
        sulfur_embed_value_budget budget;
        sulfur_embed_value_budget_start(&budget, state->context);
        PyObject *assigned = to_python(state, request->as.variable.value, 0U, &budget);
        if (assigned != NULL) {
            if (PyDict_SetItemString(state->globals, request->as.variable.name, assigned) == 0) {
                value = Py_NewRef(Py_None);
            }
            Py_DECREF(assigned);
        }
        break;
    }
    case SULFUR_EMBED_COLLECT:
        if (PyGC_Collect() >= 0) {
            value = Py_NewRef(Py_None);
        }
        break;
    case SULFUR_EMBED_LIST_VARIABLES:
        value = list_variables(state);
        break;
    default:
        status = SULFUR_STATUS_UNSUPPORTED;
        break;
    }
    if (code != NULL) {
        value = PyEval_EvalCode(code, state->globals, state->globals);
        Py_DECREF(code);
    }
    if (outer) {
        PyEval_SetTrace(NULL, NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_embed_value_budget budget;
        sulfur_embed_value_budget_start(&budget, state->context);
        status = from_python(state, value, result, 0U, &budget);
        if (status == SULFUR_STATUS_SUCCESS && state->stopped != SULFUR_EMBED_ERROR_NONE) {
            status = SULFUR_STATUS_INVALID_PROGRAM;
        }
    }
    Py_XDECREF(value);
    if (status != SULFUR_STATUS_SUCCESS && diagnostic->kind == SULFUR_EMBED_ERROR_NONE) {
        report(state, status, diagnostic);
    }
    --state->depth;
    leave(state, scope);
    return status;
}

static sulfur_status release_thread(void *user)
{
    python_state *state = user;
    if (state->thread == NULL) return SULFUR_STATUS_SUCCESS;
    if (state->python_config.allow_threads || PyThreadState_GetUnchecked() == state->thread)
        return SULFUR_STATUS_RESOURCE_BUSY;
    const python_scope scope = enter(state);
    state->transferring = true;
    PyThreadState_Clear(state->thread);
    PyThreadState_DeleteCurrent();
    state->thread = NULL;
    state->transferring = false;
    if (scope.previous != NULL) PyEval_AcquireThread(scope.previous);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status acquire_thread(void *user)
{
    python_state *state = user;
    if (state->interpreter != NULL) {
        state->thread = PyThreadState_New(state->interpreter);
        if (state->thread == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    return SULFUR_STATUS_SUCCESS;
}

const sulfur_embed_adapter *sulfur_embed_python_adapter(void)
{
    static const sulfur_embed_adapter adapter = {
        .abi_version = SULFUR_EMBED_ABI_VERSION, .struct_size = sizeof(adapter),
        .name = "python", .version = "CPython 3.15",
        .capabilities = ((SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_REGISTER_TYPED_BINDING) - 1U) &
            ~SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_PROCESS_TASKS)) |
            SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_LIST_VARIABLES) | SULFUR_EMBED_MULTIPLE_CONTEXTS | SULFUR_EMBED_INTERRUPTIBLE | SULFUR_EMBED_REENTRANT |
            SULFUR_EMBED_TIME_LIMIT | SULFUR_EMBED_ISOLATED_CONTEXTS | SULFUR_EMBED_CONCURRENT_CONTEXTS |
            SULFUR_EMBED_THREAD_HANDOFF | SULFUR_EMBED_TYPED_ARRAYS | SULFUR_EMBED_TYPED_MAPS |
            SULFUR_EMBED_TYPED_BUFFERS | SULFUR_EMBED_TYPED_OPTIONALS | SULFUR_EMBED_TYPED_CALLABLES,
        .create = create, .initialize = initialize, .destroy = destroy, .execute = execute,
        .interrupt = interrupt, .native = native, .acquire_thread = acquire_thread, .release_thread = release_thread,
    };
    return &adapter;
}
