#define _POSIX_C_SOURCE 200809L

#include "input/input_internal.h"

#include "platform/platform_internal.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct input_device {
    sulfur_input_device_information info;
    sulfur_input_control *controls;
    double *values;
    bool *known_values;
    sulfur_input_contact *contacts;
    size_t contact_count;
    size_t contact_capacity;
    bool focused;
    bool focus_known;
    bool unsynchronized;
    bool removed;
    bool pending_connection;
    bool pending_disconnection;
    uint64_t lost_count;
    uint64_t reported_lost_count;
} input_device;

typedef struct input_text_session {
    sulfur_input_text_session_id id;
    uint64_t window_id;
    sulfur_input_text_configuration config;
    char *surrounding_text;
    bool active;
} input_text_session;

typedef struct input_clipboard_request {
    sulfur_input_clipboard_request_id id;
    uint64_t window_id;
    char *mime_type;
    sulfur_input_clipboard_status status;
    sulfur_event_timer timer;
    uint64_t deadline;
    unsigned char *data;
    size_t size;
    size_t capacity;
} input_clipboard_request;

struct sulfur_input_context {
    sulfur_event_loop *loop;
    sulfur_event_context *events;
    pthread_t owner;
    input_device *devices;
    size_t device_count;
    size_t device_capacity;
    sulfur_input_device_id next_device_id;
    uint64_t next_sequence;
    uint64_t dropped_events;
    uint64_t synchronization_events;
    uint64_t retry_failures;
    sulfur_status last_retry_status;
    sulfur_event_timer retry_timer;
    uint64_t retry_delay_ns;
    bool application_initialized;
    bool native_initialized;
    input_text_session *text_sessions;
    size_t text_session_count;
    size_t text_session_capacity;
    sulfur_input_text_session_id next_text_session_id;
    sulfur_input_clipboard_selection *clipboard_selection;
    const sulfur_input_clipboard_backend *clipboard_backend;
    void *clipboard_backend_user;
    input_clipboard_request *clipboard_requests;
    size_t clipboard_request_count;
    size_t clipboard_request_capacity;
    sulfur_input_clipboard_request_id next_clipboard_request_id;
    size_t clipboard_payload_limit;
    size_t clipboard_simultaneous_limit;
    size_t clipboard_retained_limit;
    uint64_t clipboard_timeout_ns;
    bool clipboard_owned;
};

static bool valid_utf8_boundary(const char *text, size_t offset)
{
    if (text == NULL) return offset == 0U;
    size_t size = strlen(text);
    if (offset > size) return false;
    if (offset == 0U || offset == size) return true;
    const unsigned char *bytes = (const unsigned char *)text;
    return (bytes[offset] & 0xc0U) != 0x80U;
}

static bool valid_utf8(const void *data, size_t size)
{
    const unsigned char *bytes = data;
    for (size_t i = 0U; i < size;) {
        uint32_t codepoint = 0U;
        size_t width = 0U;
        if (bytes[i] <= 0x7fu) { codepoint = bytes[i]; width = 1U; }
        else if (bytes[i] >= 0xc2u && bytes[i] <= 0xdfu) { codepoint = bytes[i] & 0x1fu; width = 2U; }
        else if (bytes[i] >= 0xe0u && bytes[i] <= 0xefu) { codepoint = bytes[i] & 0x0fu; width = 3U; }
        else if (bytes[i] >= 0xf0u && bytes[i] <= 0xf4u) { codepoint = bytes[i] & 0x07u; width = 4U; }
        else return false;
        if (i + width > size) return false;
        for (size_t j = 1U; j < width; ++j) {
            if ((bytes[i + j] & 0xc0u) != 0x80u) return false;
            codepoint = (codepoint << 6) | (bytes[i + j] & 0x3fu);
        }
        if ((width == 3U && codepoint < 0x800u) ||
            (width == 4U && (codepoint < 0x10000u || codepoint > 0x10ffffu)) ||
            (codepoint >= 0xd800u && codepoint <= 0xdfffu)) return false;
        i += width;
    }
    return true;
}

bool sulfur_input_key_text_event(sulfur_input_captured_key *keys, size_t count, const sulfur_input_event *event,
    char text[5], bool *any_held)
{
    if (event == NULL || text == NULL || any_held == NULL || (keys == NULL && count != 0)) {
        return false;
    }
    text[0] = '\0';
    sulfur_input_captured_key *match = NULL, *empty = NULL;
    for (size_t i = 0; i < count; ++i) {
        sulfur_input_captured_key *key = &keys[i];
        if (key->held && key->control == event->control_index && key->device == event->device_id) {
            match = key;
            break;
        }
        if (!key->held && empty == NULL) {
            empty = key;
        }
    }
    if (event->kind == SULFUR_INPUT_KEY_PRESSED && match == NULL && empty != NULL) {
        *empty = (sulfur_input_captured_key){.control = event->control_index, .device = event->device_id, .held = true};
    } else if (match != NULL && event->kind == SULFUR_INPUT_TEXT_COMMITTED && event->text != NULL &&
        (unsigned char)event->text[0] >= 32U && event->text[0] != 127) {
        size_t length = 1;
        while (length < 4 && ((unsigned char)event->text[length] & 0xc0U) == 0x80U) {
            ++length;
        }
        if (valid_utf8(event->text, length)) {
            memcpy(match->text, event->text, length);
            match->text[length] = '\0';
            memcpy(text, match->text, length + 1U);
        }
    } else if (match != NULL && event->kind == SULFUR_INPUT_KEY_RELEASED) {
        memcpy(text, match->text, sizeof(match->text));
        *match = (sulfur_input_captured_key){0};
    }
    *any_held = false;
    for (size_t i = 0; i < count && !*any_held; ++i) {
        *any_held = keys[i].held;
    }
    return text[0] != '\0';
}

sulfur_status sulfur_input_edit_text_mode(char *text, size_t capacity, size_t *length,
    size_t delete_before, const char *insert, bool multiline, bool *changed)
{
    if (text == NULL || length == NULL || changed == NULL || *length >= capacity ||
        text[*length] != '\0') {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t previous = *length;
    size_t cursor = delete_before > previous ? 0 : previous - delete_before;
    while (cursor > 0 && ((unsigned char)text[cursor] & 0xc0U) == 0x80U) {
        --cursor;
    }
    bool modified = cursor != previous;
    if (insert != NULL) {
        const size_t room = capacity - 1U - cursor;
        size_t bytes = strnlen(insert, room);
        while (bytes != 0 && ((unsigned char)insert[bytes] & 0xc0U) == 0x80U) {
            --bytes;
        }
        if (!valid_utf8(insert, bytes)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        memmove(text + cursor, insert, bytes);
        const char *input = text + cursor;
        for (size_t i = 0; i < bytes; ++i) {
            const unsigned char value = (unsigned char)input[i];
            if (value >= 32U && value != 127U) {
                text[cursor++] = input[i];
                modified = true;
            } else if (multiline && (value == '\n' || value == '\r' || value == '\t')) {
                text[cursor++] = value == '\r' ? '\n' : input[i];
                modified = true;
                if (value == '\r' && i + 1U < bytes && input[i + 1U] == '\n') {
                    ++i;
                }
            }
        }
    }
    text[cursor] = '\0';
    *length = cursor;
    *changed = modified;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_input_edit_text(char *text, size_t capacity, size_t *length,
    size_t delete_before, const char *insert, bool *changed)
{
    return sulfur_input_edit_text_mode(text, capacity, length, delete_before, insert, false, changed);
}

static sulfur_status copy_clipboard_event(void *destination, const void *source, void *user)
{
    (void)user;
    const sulfur_input_clipboard_event *from = source;
    sulfur_input_clipboard_event *to = destination;
    *to = *from;
    to->mime_type = NULL;
    to->data = NULL;
    if (from->mime_type != NULL) {
        to->mime_type = strdup(from->mime_type);
        if (to->mime_type == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (from->size != 0U) {
        if (from->data == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
        void *copy = malloc(from->size);
        if (copy == NULL) { free((void *)to->mime_type); return SULFUR_STATUS_ALLOCATION_FAILED; }
        memcpy(copy, from->data, from->size);
        to->data = copy;
    }
    return SULFUR_STATUS_SUCCESS;
}

static void destroy_clipboard_event(void *payload, void *user)
{
    (void)user;
    sulfur_input_clipboard_event *event = payload;
    free((void *)event->mime_type);
    free((void *)event->data);
}

const sulfur_event_type sulfur_input_clipboard_event_type = {
    .size = sizeof(sulfur_input_clipboard_event),
    .copy = copy_clipboard_event,
    .destroy = destroy_clipboard_event,
};

static bool owner_thread(const sulfur_input_context *context)
{
    return pthread_equal(context->owner, pthread_self()) != 0;
}

static input_device *find_device(const sulfur_input_context *context,
                                 sulfur_input_device_id id)
{
    for (size_t i = 0U; i < context->device_count; ++i) {
        if (context->devices[i].info.id == id && !context->devices[i].removed) {
            return &context->devices[i];
        }
    }
    return NULL;
}

static void free_device(input_device *device)
{
    free((void *)device->info.name);
    free((void *)device->info.manufacturer);
    free((void *)device->info.persistent_id);
    free(device->controls);
    free(device->values);
    free(device->known_values);
    free(device->contacts);
}

static sulfur_status copy_string(const char *source, const char **destination)
{
    *destination = source == NULL ? NULL : strdup(source);
    return source == NULL || *destination != NULL
        ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_ALLOCATION_FAILED;
}

static uint64_t monotonic_now(void)
{
    struct timespec now = {0};
    if (sulfur_monotonic_time(&now) != 0) {
        return 0U;
    }
    return (uint64_t)now.tv_sec * 1000000000U + (uint64_t)now.tv_nsec;
}

static sulfur_status enqueue(sulfur_input_context *context,
                              const sulfur_input_event *source)
{
    if (context->events == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_input_event event = *source;
    event.sequence = ++context->next_sequence;
    if (event.monotonic_ns == 0U) {
        event.monotonic_ns = monotonic_now();
    }
    return sulfur_event_enqueue(context->events, &sulfur_input_event_type, &event);
}

static void retry_synchronization(void *user);

static void schedule_retry(sulfur_input_context *context)
{
    if (context->loop != NULL && context->retry_timer == 0U) {
        if (context->retry_delay_ns == 0U) {
            context->retry_delay_ns = 1000000U;
        }
        sulfur_status status = sulfur_event_loop_after(context->loop,
            context->retry_delay_ns, retry_synchronization, context,
            &context->retry_timer);
        context->last_retry_status = status;
        if (status != SULFUR_STATUS_SUCCESS) {
            ++context->retry_failures;
        }
    }
}

static void backoff_retry(sulfur_input_context *context)
{
    if (context->retry_delay_ns < 128000000U) {
        context->retry_delay_ns = context->retry_delay_ns == 0U
            ? 1000000U : context->retry_delay_ns * 2U;
    }
    schedule_retry(context);
}

static void note_loss(sulfur_input_context *context, input_device *device)
{
    ++context->dropped_events;
    if (device != NULL) {
        device->unsynchronized = true;
        ++device->lost_count;
    }
    schedule_retry(context);
}

static void try_synchronization(sulfur_input_context *context)
{
    for (size_t i = 0U; i < context->device_count;) {
        input_device *device = &context->devices[i];
        if (!device->unsynchronized) {
            ++i;
            continue;
        }
        if (device->lost_count != device->reported_lost_count) {
            sulfur_input_event lost = {
                .kind = SULFUR_INPUT_EVENTS_LOST,
                .device_id = device->info.id,
                .lost_count = device->lost_count - device->reported_lost_count,
            };
            if (enqueue(context, &lost) != SULFUR_STATUS_SUCCESS) {
                backoff_retry(context);
                return;
            }
            device->reported_lost_count = device->lost_count;
        }
        if (device->pending_connection) {
            sulfur_input_event connected = {
                .kind = SULFUR_INPUT_DEVICE_CONNECTED,
                .device_id = device->info.id,
            };
            if (enqueue(context, &connected) != SULFUR_STATUS_SUCCESS) {
                backoff_retry(context);
                return;
            }
            device->pending_connection = false;
        }
        if (device->pending_disconnection) {
            sulfur_input_event disconnected = {
                .kind = SULFUR_INPUT_DEVICE_DISCONNECTED,
                .device_id = device->info.id,
            };
            if (enqueue(context, &disconnected) != SULFUR_STATUS_SUCCESS) {
                backoff_retry(context);
                return;
            }
            device->pending_disconnection = false;
        }
        sulfur_input_event synchronized = {
            .kind = SULFUR_INPUT_STATE_SYNCHRONIZED,
            .device_id = device->info.id,
        };
        if (enqueue(context, &synchronized) != SULFUR_STATUS_SUCCESS) {
            backoff_retry(context);
            return;
        }
        device->unsynchronized = false;
        device->lost_count = 0U;
        device->reported_lost_count = 0U;
        ++context->synchronization_events;
        if (device->removed) {
            free_device(device);
            memmove(device, device + 1U,
                    (context->device_count - i - 1U) * sizeof(*device));
            --context->device_count;
        } else {
            ++i;
        }
    }
    context->retry_delay_ns = 0U;
}

static void retry_synchronization(void *user)
{
    sulfur_input_context *context = user;
    context->retry_timer = 0U;
    try_synchronization(context);
}

sulfur_status sulfur_input_context_create(sulfur_input_context **context)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *context = calloc(1U, sizeof(**context));
    if (*context == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    (*context)->owner = pthread_self();
    (*context)->next_device_id = 1U;
    (*context)->next_text_session_id = 1U;
    (*context)->next_clipboard_request_id = 1U;
    (*context)->clipboard_payload_limit = 16U * 1024U * 1024U;
    (*context)->clipboard_simultaneous_limit = 8U;
    (*context)->clipboard_retained_limit = 64U * 1024U * 1024U;
    (*context)->clipboard_timeout_ns = 10000000000U;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_input_context_destroy(sulfur_input_context *context)
{
    if (context == NULL || !owner_thread(context)) {
        return;
    }
    if (context->loop != NULL &&
        sulfur_input_detach_event_loop(context) != SULFUR_STATUS_SUCCESS) {
        return;
    }
    for (size_t i = 0U; i < context->device_count; ++i) {
        free_device(&context->devices[i]);
    }
    free(context->devices);
    for (size_t i = 0U; i < context->text_session_count; ++i)
        free(context->text_sessions[i].surrounding_text);
    free(context->text_sessions);
    sulfur_input_clipboard_selection_release(context->clipboard_selection);
    for (size_t i = 0U; i < context->clipboard_request_count; ++i) {
        free(context->clipboard_requests[i].mime_type);
        free(context->clipboard_requests[i].data);
    }
    free(context->clipboard_requests);
    free(context);
}

sulfur_status sulfur_input_attach_event_loop(sulfur_input_context *context,
                                             sulfur_event_loop *loop)
{
    if (context == NULL || loop == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!owner_thread(context) || !sulfur_event_loop_is_owner_thread(loop)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (context->loop != NULL) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_event_context *events = NULL;
    sulfur_status status = sulfur_event_loop_get_events(loop, &events);
    if (status == SULFUR_STATUS_SUCCESS) {
        context->loop = loop;
        context->events = events;
        for (size_t i = 0U; i < context->device_count; ++i) {
            if (context->devices[i].unsynchronized) {
                schedule_retry(context);
                break;
            }
        }
    }
    return status;
}

static void clipboard_cancel_all(sulfur_input_context *context);

sulfur_status sulfur_input_detach_event_loop(sulfur_input_context *context)
{
    if (context == NULL || context->loop == NULL || !owner_thread(context)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (context->retry_timer != 0U) {
        sulfur_status status = sulfur_event_loop_cancel_timer(context->loop,
                                                               context->retry_timer);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        context->retry_timer = 0U;
    }
    clipboard_cancel_all(context);
    context->loop = NULL;
    context->events = NULL;
    return SULFUR_STATUS_SUCCESS;
}

static bool is_native_backend(sulfur_input_backend backend)
{
#ifdef _WIN32
    return backend == SULFUR_INPUT_BACKEND_WIN32;
#else
    return backend == SULFUR_INPUT_BACKEND_WAYLAND;
#endif
}

sulfur_status sulfur_input_backend_available(sulfur_input_backend backend,
                                              bool *available)
{
    if (available == NULL || backend < SULFUR_INPUT_BACKEND_APPLICATION ||
        backend > SULFUR_INPUT_BACKEND_WIN32) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *available = backend == SULFUR_INPUT_BACKEND_APPLICATION || is_native_backend(backend);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_input_backend_initialize(sulfur_input_context *context,
                                               sulfur_input_backend backend)
{
    if (context == NULL || !owner_thread(context)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (backend != SULFUR_INPUT_BACKEND_APPLICATION && !is_native_backend(backend)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    bool *initialized = backend == SULFUR_INPUT_BACKEND_APPLICATION
        ? &context->application_initialized : &context->native_initialized;
    if (*initialized) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    *initialized = true;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_input_device_register(sulfur_input_context *context,
    const sulfur_input_device_information *info, const sulfur_input_control *controls,
    size_t control_count, sulfur_input_device_id *device_id)
{
    if (context == NULL || info == NULL || device_id == NULL ||
        (control_count != 0U && controls == NULL) || !owner_thread(context)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!((info->backend == SULFUR_INPUT_BACKEND_APPLICATION && context->application_initialized) ||
          (is_native_backend(info->backend) && context->native_initialized))) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (info->physical_device && info->virtual_device) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (context->next_device_id == UINT64_MAX ||
        control_count > SIZE_MAX / sizeof(sulfur_input_control) ||
        control_count > SIZE_MAX / sizeof(double)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    input_device device = {.info = *info};
    device.info.id = context->next_device_id;
    device.info.control_count = control_count;
    device.info.name = NULL;
    device.info.manufacturer = NULL;
    device.info.persistent_id = NULL;
    sulfur_status status = copy_string(info->name, &device.info.name);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = copy_string(info->manufacturer, &device.info.manufacturer);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = copy_string(info->persistent_id, &device.info.persistent_id);
    }
    if (status == SULFUR_STATUS_SUCCESS && control_count != 0U) {
        device.controls = malloc(control_count * sizeof(*device.controls));
        device.values = calloc(control_count, sizeof(*device.values));
        device.known_values = calloc(control_count, sizeof(*device.known_values));
        if (device.controls == NULL || device.values == NULL ||
            device.known_values == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        } else {
            memcpy(device.controls, controls, control_count * sizeof(*controls));
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        free_device(&device);
        return status;
    }
    if (context->device_count == context->device_capacity) {
        size_t capacity = context->device_capacity == 0U ? 4U : context->device_capacity * 2U;
        if (capacity < context->device_capacity || capacity > SIZE_MAX / sizeof(*context->devices)) {
            free_device(&device);
            return SULFUR_STATUS_INVALID_RANGE;
        }
        input_device *grown = realloc(context->devices, capacity * sizeof(*grown));
        if (grown == NULL) {
            free_device(&device);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        context->devices = grown;
        context->device_capacity = capacity;
    }
    context->devices[context->device_count++] = device;
    *device_id = context->next_device_id++;
    sulfur_input_event connected = {
        .kind = SULFUR_INPUT_DEVICE_CONNECTED,
        .device_id = *device_id,
    };
    status = enqueue(context, &connected);
    if (status != SULFUR_STATUS_SUCCESS) {
        context->devices[context->device_count - 1U].pending_connection = true;
        note_loss(context, &context->devices[context->device_count - 1U]);
    }
    return status == SULFUR_STATUS_RESOURCE_BUSY ? SULFUR_STATUS_SUCCESS : status;
}

sulfur_status sulfur_input_device_remove(sulfur_input_context *context,
                                         sulfur_input_device_id device_id)
{
    if (context == NULL || !owner_thread(context)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0U; i < context->device_count; ++i) {
        if (context->devices[i].info.id == device_id && !context->devices[i].removed) {
            sulfur_status status = SULFUR_STATUS_SUCCESS;
            if (context->devices[i].unsynchronized) {
                context->devices[i].pending_disconnection = true;
            } else {
                sulfur_input_event removed = {
                    .kind = SULFUR_INPUT_DEVICE_DISCONNECTED,
                    .device_id = device_id,
                };
                status = enqueue(context, &removed);
                if (status != SULFUR_STATUS_SUCCESS) {
                    context->devices[i].pending_disconnection = true;
                    note_loss(context, &context->devices[i]);
                }
            }
            if (context->devices[i].unsynchronized) {
                context->devices[i].removed = true;
            } else {
                free_device(&context->devices[i]);
                memmove(&context->devices[i], &context->devices[i + 1U],
                        (context->device_count - i - 1U) * sizeof(*context->devices));
                --context->device_count;
            }
            return status == SULFUR_STATUS_RESOURCE_BUSY ? SULFUR_STATUS_SUCCESS : status;
        }
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_input_device_count(const sulfur_input_context *context,
                                        size_t *count)
{
    if (context == NULL || count == NULL || !owner_thread(context)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *count = 0U;
    for (size_t i = 0U; i < context->device_count; ++i) {
        *count += !context->devices[i].removed;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_input_device_at(const sulfur_input_context *context,
                                     size_t index, sulfur_input_device_information *info)
{
    if (context == NULL || info == NULL || !owner_thread(context)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0U; i < context->device_count; ++i) {
        if (context->devices[i].removed) {
            continue;
        }
        if (index == 0U) {
            *info = context->devices[i].info;
            return SULFUR_STATUS_SUCCESS;
        }
        --index;
    }
    return SULFUR_STATUS_INVALID_RANGE;
}

sulfur_status sulfur_input_device_get(const sulfur_input_context *context,
    sulfur_input_device_id device_id, sulfur_input_device_information *info)
{
    if (context == NULL || info == NULL || !owner_thread(context)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    input_device *device = find_device(context, device_id);
    if (device == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *info = device->info;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_input_control_get(const sulfur_input_context *context,
    sulfur_input_device_id device_id, size_t index, sulfur_input_control *control)
{
    if (context == NULL || control == NULL || !owner_thread(context)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    input_device *device = find_device(context, device_id);
    if (device == NULL || index >= device->info.control_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *control = device->controls[index];
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_input_state_get(const sulfur_input_context *context,
    sulfur_input_device_id device_id, size_t index, double *value)
{
    if (context == NULL || value == NULL || !owner_thread(context)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    input_device *device = find_device(context, device_id);
    if (device == NULL || index >= device->info.control_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (device->controls[index].kind == SULFUR_INPUT_CONTROL_RELATIVE_AXIS) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (!device->known_values[index]) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    *value = device->values[index];
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_input_focus_get(const sulfur_input_context *context,
    sulfur_input_device_id device_id, bool *focused)
{
    if (context == NULL || focused == NULL || !owner_thread(context)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    input_device *device = find_device(context, device_id);
    if (device == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!device->focus_known) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    *focused = device->focused;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_input_contact_count(const sulfur_input_context *context,
    sulfur_input_device_id device_id, size_t *count)
{
    if (context == NULL || count == NULL || !owner_thread(context)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    input_device *device = find_device(context, device_id);
    if (device == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *count = device->contact_count;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_input_contact_at(const sulfur_input_context *context,
    sulfur_input_device_id device_id, size_t index, sulfur_input_contact *contact)
{
    if (context == NULL || contact == NULL || !owner_thread(context)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    input_device *device = find_device(context, device_id);
    if (device == NULL || index >= device->contact_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *contact = device->contacts[index];
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status update_contact(input_device *device,
                                     const sulfur_input_event *event)
{
    size_t index = 0U;
    while (index < device->contact_count &&
           device->contacts[index].id != event->contact_id) {
        ++index;
    }
    if (event->kind == SULFUR_INPUT_CONTACT_ENDED ||
        event->kind == SULFUR_INPUT_CONTACT_CANCELLED) {
        if (index == device->contact_count) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        memmove(&device->contacts[index], &device->contacts[index + 1U],
                (device->contact_count - index - 1U) * sizeof(*device->contacts));
        --device->contact_count;
        return SULFUR_STATUS_SUCCESS;
    }
    if (index == device->contact_count) {
        if (event->kind != SULFUR_INPUT_CONTACT_BEGAN) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (device->contact_count == device->contact_capacity) {
            size_t capacity = device->contact_capacity == 0U
                ? 4U : device->contact_capacity * 2U;
            if (capacity < device->contact_capacity ||
                capacity > SIZE_MAX / sizeof(*device->contacts)) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            sulfur_input_contact *grown = realloc(device->contacts,
                                                  capacity * sizeof(*grown));
            if (grown == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            device->contacts = grown;
            device->contact_capacity = capacity;
        }
        ++device->contact_count;
    } else if (event->kind == SULFUR_INPUT_CONTACT_BEGAN) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    device->contacts[index] = (sulfur_input_contact){
        .id = event->contact_id, .x = event->x, .y = event->y,
    };
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_input_publish(sulfur_input_context *context,
                                    const sulfur_input_event *event)
{
    if (context == NULL || event == NULL || !owner_thread(context) ||
        (event->native_size != 0U && event->native_data == NULL) ||
        event->kind < SULFUR_INPUT_DEVICE_CONNECTED ||
        event->kind > SULFUR_INPUT_MODIFIERS_CHANGED) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (event->kind == SULFUR_INPUT_DEVICE_CONNECTED ||
        event->kind == SULFUR_INPUT_DEVICE_DISCONNECTED ||
        event->kind == SULFUR_INPUT_EVENTS_LOST ||
        event->kind == SULFUR_INPUT_STATE_SYNCHRONIZED) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    input_device *device = find_device(context, event->device_id);
    if (device == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    bool state_event = event->kind == SULFUR_INPUT_KEY_PRESSED ||
        event->kind == SULFUR_INPUT_KEY_RELEASED ||
        event->kind == SULFUR_INPUT_BUTTON_PRESSED ||
        event->kind == SULFUR_INPUT_BUTTON_RELEASED ||
        event->kind == SULFUR_INPUT_ABSOLUTE_CHANGED ||
        event->kind == SULFUR_INPUT_SWITCH_CHANGED;
    if (state_event) {
        if (event->control_index >= device->info.control_count) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        device->values[event->control_index] =
            event->kind == SULFUR_INPUT_KEY_PRESSED ||
            event->kind == SULFUR_INPUT_BUTTON_PRESSED ? 1.0 :
            event->kind == SULFUR_INPUT_KEY_RELEASED ||
            event->kind == SULFUR_INPUT_BUTTON_RELEASED ? 0.0 : event->value;
        device->known_values[event->control_index] = true;
    }
    if (event->kind == SULFUR_INPUT_FOCUS_CHANGED) {
        device->focused = event->focused;
        device->focus_known = true;
        if (!event->focused) {
            for (size_t i = 0U; i < device->info.control_count; ++i) {
                if (device->controls[i].kind == SULFUR_INPUT_CONTROL_KEY ||
                    device->controls[i].kind == SULFUR_INPUT_CONTROL_BUTTON) {
                    device->values[i] = 0.0;
                    device->known_values[i] = true;
                }
            }
            device->contact_count = 0U;
        }
    }
    if (event->kind == SULFUR_INPUT_CONTACT_BEGAN ||
        event->kind == SULFUR_INPUT_CONTACT_MOVED ||
        event->kind == SULFUR_INPUT_CONTACT_ENDED ||
        event->kind == SULFUR_INPUT_CONTACT_CANCELLED) {
        sulfur_status status = update_contact(device, event);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    if (device->unsynchronized) {
        try_synchronization(context);
        if (device->unsynchronized) {
            note_loss(context, device);
            return SULFUR_STATUS_SUCCESS;
        }
    }
    sulfur_status status = enqueue(context, event);
    if (status != SULFUR_STATUS_SUCCESS) {
        note_loss(context, device);
    }
    return status == SULFUR_STATUS_RESOURCE_BUSY ? SULFUR_STATUS_SUCCESS : status;
}

sulfur_status sulfur_input_get_diagnostics(const sulfur_input_context *context,
                                            sulfur_input_diagnostics *diagnostics)
{
    if (context == NULL || diagnostics == NULL || !owner_thread(context)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *diagnostics = (sulfur_input_diagnostics){
        .dropped_events = context->dropped_events,
        .synchronization_events = context->synchronization_events,
        .retry_failures = context->retry_failures,
        .last_retry_status = context->last_retry_status,
    };
    for (size_t i = 0U; i < context->device_count; ++i) {
        diagnostics->unsynchronized_devices += context->devices[i].unsynchronized;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_input_text_session_start(sulfur_input_context *context,
    uint64_t window_id, const sulfur_input_text_configuration *config,
    sulfur_input_text_session_id *session_id)
{
    if (context == NULL || config == NULL || session_id == NULL || !owner_thread(context))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    if (config->purpose > SULFUR_INPUT_TEXT_PURPOSE_SEARCH)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    if (config->surrounding_text != NULL &&
        (!config->allow_surrounding_text ||
         (config->purpose == SULFUR_INPUT_TEXT_PURPOSE_PASSWORD ||
          config->purpose == SULFUR_INPUT_TEXT_PURPOSE_PIN)))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    if (config->surrounding_text != NULL &&
        (!valid_utf8(config->surrounding_text, strlen(config->surrounding_text)) ||
         !valid_utf8_boundary(config->surrounding_text, config->caret_offset) ||
         !valid_utf8_boundary(config->surrounding_text, config->selection_anchor_offset)))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    if (context->text_session_count == context->text_session_capacity) {
        size_t capacity = context->text_session_capacity == 0U ? 4U : context->text_session_capacity * 2U;
        if (capacity < context->text_session_capacity || capacity > SIZE_MAX / sizeof(input_text_session))
            return SULFUR_STATUS_INVALID_RANGE;
        input_text_session *grown = realloc(context->text_sessions, capacity * sizeof(*grown));
        if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        context->text_sessions = grown;
        context->text_session_capacity = capacity;
    }
    for (size_t i = 0U; i < context->text_session_count; ++i)
        if (context->text_sessions[i].active && context->text_sessions[i].window_id == window_id)
            context->text_sessions[i].active = false;
    input_text_session session = {.id = context->next_text_session_id++, .window_id = window_id,
                                  .config = *config, .active = true};
    if (config->surrounding_text != NULL) {
        session.surrounding_text = strdup(config->surrounding_text);
        if (session.surrounding_text == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        session.config.surrounding_text = session.surrounding_text;
    }
    if (session.id == UINT64_MAX) return SULFUR_STATUS_INVALID_RANGE;
    context->text_sessions[context->text_session_count++] = session;
    *session_id = session.id;
    return SULFUR_STATUS_SUCCESS;
}

static input_text_session *find_text_session(sulfur_input_context *context,
                                             sulfur_input_text_session_id id)
{
    for (size_t i = 0U; i < context->text_session_count; ++i)
        if (context->text_sessions[i].id == id) return &context->text_sessions[i];
    return NULL;
}

sulfur_status sulfur_input_text_session_update(sulfur_input_context *context,
    sulfur_input_text_session_id session_id, const sulfur_input_text_configuration *config)
{
    if (context == NULL || config == NULL || !owner_thread(context)) return SULFUR_STATUS_INVALID_ARGUMENT;
    input_text_session *session = find_text_session(context, session_id);
    if (session == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (config->surrounding_text != NULL &&
        (!valid_utf8(config->surrounding_text, strlen(config->surrounding_text)) ||
         !valid_utf8_boundary(config->surrounding_text, config->caret_offset) ||
         !valid_utf8_boundary(config->surrounding_text, config->selection_anchor_offset)))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    free(session->surrounding_text);
    session->surrounding_text = config->surrounding_text == NULL ? NULL : strdup(config->surrounding_text);
    if (config->surrounding_text != NULL && session->surrounding_text == NULL)
        return SULFUR_STATUS_ALLOCATION_FAILED;
    session->config = *config;
    session->config.surrounding_text = session->surrounding_text;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_input_text_session_stop(sulfur_input_context *context,
                                               sulfur_input_text_session_id session_id)
{
    if (context == NULL || !owner_thread(context)) return SULFUR_STATUS_INVALID_ARGUMENT;
    input_text_session *session = find_text_session(context, session_id);
    if (session == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    session->active = false;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_input_text_session_cancel(sulfur_input_context *context,
                                                sulfur_input_text_session_id session_id)
{
    if (context == NULL || !owner_thread(context)) return SULFUR_STATUS_INVALID_ARGUMENT;
    input_text_session *session = find_text_session(context, session_id);
    if (session == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (context->events != NULL) {
        sulfur_input_event event = {.kind = SULFUR_INPUT_TEXT_PREEDIT,
            .window_id = session->window_id, .text_session_id = session_id,
            .text = "", .text_transaction = true};
        (void)enqueue(context, &event);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_input_text_session_get_active(const sulfur_input_context *context,
    uint64_t window_id, sulfur_input_text_session_id *session_id)
{
    if (context == NULL || session_id == NULL || !owner_thread(context)) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (size_t i = 0U; i < context->text_session_count; ++i)
        if (context->text_sessions[i].active && context->text_sessions[i].window_id == window_id) {
            *session_id = context->text_sessions[i].id;
            return SULFUR_STATUS_SUCCESS;
        }
    *session_id = 0U;
    return SULFUR_STATUS_RESOURCE_BUSY;
}

sulfur_status sulfur_input_text_session_get_configuration(const sulfur_input_context *context,
    sulfur_input_text_session_id session_id, sulfur_input_text_configuration *config)
{
    if (context == NULL || config == NULL || !owner_thread(context)) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (size_t i = 0U; i < context->text_session_count; ++i)
        if (context->text_sessions[i].id == session_id) {
            *config = context->text_sessions[i].config;
            config->surrounding_text = context->text_sessions[i].surrounding_text;
            return SULFUR_STATUS_SUCCESS;
        }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_input_text_session_available(const sulfur_input_context *context,
    uint64_t window_id, bool *available)
{
    if (context == NULL || available == NULL || !owner_thread(context)) return SULFUR_STATUS_INVALID_ARGUMENT;
    *available = false;
    for (size_t i = 0U; i < context->text_session_count; ++i)
        if (context->text_sessions[i].active && context->text_sessions[i].window_id == window_id) {
            *available = true;
            break;
        }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_input_text_inject(sulfur_input_context *context,
    uint64_t window_id, sulfur_input_text_session_id session_id,
    sulfur_input_device_id device_id, sulfur_input_event_kind kind,
    const char *text, size_t preedit_caret,
    size_t preedit_selection_start, size_t preedit_selection_end,
    size_t delete_before, size_t delete_after, bool transaction)
{
    if (context == NULL || !owner_thread(context) ||
        (kind != SULFUR_INPUT_TEXT_PREEDIT && kind != SULFUR_INPUT_TEXT_COMMITTED))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    input_text_session *session = find_text_session(context, session_id);
    if (session == NULL || !session->active || session->window_id != window_id)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    if (text != NULL && (!valid_utf8(text, strlen(text)) ||
                         !valid_utf8_boundary(text, preedit_caret) ||
                         !valid_utf8_boundary(text, preedit_selection_start) ||
                         !valid_utf8_boundary(text, preedit_selection_end)))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_input_event event = {.kind = kind, .device_id = device_id,
        .window_id = window_id, .text_session_id = session_id, .text = text,
        .preedit_caret = preedit_caret,
        .preedit_selection_start = preedit_selection_start,
        .preedit_selection_end = preedit_selection_end,
        .delete_before = delete_before, .delete_after = delete_after,
        .text_transaction = transaction};
    sulfur_status status = enqueue(context, &event);
    return status == SULFUR_STATUS_RESOURCE_BUSY ? SULFUR_STATUS_SUCCESS : status;
}

sulfur_status sulfur_input_clipboard_set_limits(sulfur_input_context *context,
    size_t payload_limit, size_t simultaneous_limit,
    size_t retained_memory_limit, uint64_t timeout_ns)
{
    if (context == NULL || !owner_thread(context) ||
        payload_limit == 0U || simultaneous_limit == 0U || timeout_ns == 0U)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    context->clipboard_payload_limit = payload_limit;
    context->clipboard_simultaneous_limit = simultaneous_limit;
    context->clipboard_retained_limit = retained_memory_limit;
    context->clipboard_timeout_ns = timeout_ns;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_input_clipboard_get_limits(const sulfur_input_context *context,
    size_t *payload_limit, uint64_t *timeout_nanoseconds)
{
    *payload_limit = context->clipboard_payload_limit;
    *timeout_nanoseconds = context->clipboard_timeout_ns;
}

sulfur_input_clipboard_selection *sulfur_input_clipboard_selection_retain(
    sulfur_input_clipboard_selection *selection)
{
    if (selection != NULL) ++selection->references;
    return selection;
}

void sulfur_input_clipboard_selection_release(sulfur_input_clipboard_selection *selection)
{
    if (selection == NULL || --selection->references != 0U) return;
    for (size_t i = 0U; i < selection->count; ++i) {
        free((void *)selection->formats[i].mime_type);
        free((void *)selection->formats[i].data);
    }
    free(selection->formats);
    free(selection);
}

sulfur_input_clipboard_selection *sulfur_input_clipboard_selection_create(
    const sulfur_input_clipboard_data *formats, size_t count)
{
    sulfur_input_clipboard_selection *selection = calloc(1U, sizeof(*selection));
    if (selection == NULL) return NULL;
    selection->references = 1U;
    selection->formats = calloc(count == 0U ? 1U : count, sizeof(*selection->formats));
    if (selection->formats == NULL) {
        sulfur_input_clipboard_selection_release(selection);
        return NULL;
    }
    for (size_t i = 0U; i < count; ++i) {
        sulfur_input_clipboard_data *format = &selection->formats[selection->count++];
        format->mime_type = strdup(formats[i].mime_type);
        void *data = formats[i].size == 0U ? NULL : malloc(formats[i].size);
        format->data = data;
        if (format->mime_type == NULL || (formats[i].size != 0U && data == NULL)) {
            sulfur_input_clipboard_selection_release(selection);
            return NULL;
        }
        if (formats[i].size != 0U) memcpy(data, formats[i].data, formats[i].size);
        format->size = formats[i].size;
    }
    return selection;
}

static void clipboard_notify(sulfur_input_context *context,
    sulfur_input_clipboard_event_kind kind, uint64_t window_id)
{
    if (context->events == NULL) return;
    const sulfur_input_clipboard_event event = {.kind = kind, .window_id = window_id,
        .monotonic_ns = monotonic_now()};
    (void)sulfur_event_enqueue(context->events, &sulfur_input_clipboard_event_type, &event);
}

static void clipboard_select(sulfur_input_context *context, uint64_t window_id,
    sulfur_input_clipboard_selection *selection, bool owned)
{
    const bool lost = context->clipboard_owned && !owned;
    const bool was_available = context->clipboard_selection != NULL;
    sulfur_input_clipboard_selection *previous = context->clipboard_selection;
    context->clipboard_selection = sulfur_input_clipboard_selection_retain(selection);
    context->clipboard_owned = owned;
    sulfur_input_clipboard_selection_release(previous);
    if (lost) clipboard_notify(context, SULFUR_INPUT_CLIPBOARD_OWNERSHIP_LOST, window_id);
    if (was_available != (selection != NULL))
        clipboard_notify(context, SULFUR_INPUT_CLIPBOARD_AVAILABILITY_CHANGED, window_id);
    if (selection != NULL) clipboard_notify(context, SULFUR_INPUT_CLIPBOARD_SELECTION_CHANGED, window_id);
}

void sulfur_input_clipboard_select(sulfur_input_context *context,
    sulfur_input_clipboard_selection *selection, bool owned)
{
    clipboard_select(context, 0U, selection, owned);
}

static size_t clipboard_retained(const sulfur_input_context *context)
{
    size_t retained = 0U;
    if (context->clipboard_selection != NULL)
        for (size_t i = 0U; i < context->clipboard_selection->count; ++i)
            retained += context->clipboard_selection->formats[i].size;
    for (size_t i = 0U; i < context->clipboard_request_count; ++i)
        retained += context->clipboard_requests[i].size;
    return retained;
}

static input_clipboard_request *find_pending_request(sulfur_input_context *context,
    sulfur_input_clipboard_request_id id)
{
    for (size_t i = 0U; i < context->clipboard_request_count; ++i)
        if (context->clipboard_requests[i].id == id &&
            context->clipboard_requests[i].status == SULFUR_INPUT_CLIPBOARD_PENDING)
            return &context->clipboard_requests[i];
    return NULL;
}

static sulfur_status clipboard_complete(sulfur_input_context *context, input_clipboard_request *request,
    sulfur_input_clipboard_status outcome, sulfur_status reason)
{
    if (request->timer != 0U) {
        (void)sulfur_event_loop_cancel_timer(context->loop, request->timer);
        request->timer = 0U;
    }
    const bool complete = outcome == SULFUR_INPUT_CLIPBOARD_COMPLETE;
    const sulfur_input_clipboard_event event = {
        .kind = complete ? SULFUR_INPUT_CLIPBOARD_DATA_COMPLETE
            : outcome == SULFUR_INPUT_CLIPBOARD_CANCELLED ? SULFUR_INPUT_CLIPBOARD_TRANSFER_CANCELLED
            : SULFUR_INPUT_CLIPBOARD_TRANSFER_FAILED,
        .request_id = request->id, .window_id = request->window_id, .mime_type = request->mime_type,
        .data = complete ? request->data : NULL, .size = complete ? request->size : 0U,
        .status = reason, .monotonic_ns = monotonic_now(),
    };
    request->status = outcome;
    sulfur_status status = context->events == NULL ? SULFUR_STATUS_SUCCESS
        : sulfur_event_enqueue(context->events, &sulfur_input_clipboard_event_type, &event);
    if (complete && status != SULFUR_STATUS_SUCCESS) request->status = SULFUR_INPUT_CLIPBOARD_FAILED;
    free(request->data);
    request->data = NULL;
    request->size = request->capacity = 0U;
    return status;
}

sulfur_status sulfur_input_clipboard_receive(sulfur_input_context *context,
    sulfur_input_clipboard_request_id id, const void *data, size_t size)
{
    input_clipboard_request *request = find_pending_request(context, id);
    if (request == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (size == 0U) return SULFUR_STATUS_SUCCESS;
    const size_t retained = clipboard_retained(context);
    if (size > context->clipboard_payload_limit ||
        request->size > context->clipboard_payload_limit - size ||
        size > context->clipboard_retained_limit || retained > context->clipboard_retained_limit - size)
        return SULFUR_STATUS_INVALID_RANGE;
    const size_t needed = request->size + size;
    if (needed > request->capacity) {
        size_t capacity = request->capacity > context->clipboard_payload_limit / 2U
            ? context->clipboard_payload_limit : request->capacity * 2U;
        if (capacity < needed) capacity = needed;
        unsigned char *grown = realloc(request->data, capacity);
        if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        request->data = grown;
        request->capacity = capacity;
    }
    memcpy(request->data + request->size, data, size);
    request->size = needed;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_input_clipboard_finish(sulfur_input_context *context,
    sulfur_input_clipboard_request_id id, sulfur_status status)
{
    input_clipboard_request *request = find_pending_request(context, id);
    if (request == NULL) return;
    if (status == SULFUR_STATUS_SUCCESS &&
        (strcmp(request->mime_type, SULFUR_CLIPBOARD_TEXT) == 0 ||
         strcmp(request->mime_type, SULFUR_CLIPBOARD_PLAIN_TEXT) == 0) &&
        !valid_utf8(request->data, request->size))
        status = SULFUR_STATUS_TRANSFER_FAILED;
    (void)clipboard_complete(context, request, status == SULFUR_STATUS_SUCCESS
        ? SULFUR_INPUT_CLIPBOARD_COMPLETE : SULFUR_INPUT_CLIPBOARD_FAILED, status);
}

static void clipboard_expire(void *user)
{
    sulfur_input_context *context = user;
    const uint64_t now = sulfur_event_loop_now_nanoseconds(context->loop);
    for (size_t i = 0U; i < context->clipboard_request_count; ++i) {
        input_clipboard_request *request = &context->clipboard_requests[i];
        if (request->timer == 0U || request->deadline > now) continue;
        request->timer = 0U;
        if (context->clipboard_backend != NULL)
            context->clipboard_backend->cancel(context->clipboard_backend_user, request->id);
        (void)clipboard_complete(context, request, SULFUR_INPUT_CLIPBOARD_FAILED,
                                 SULFUR_STATUS_TRANSFER_FAILED);
    }
}

static sulfur_status clipboard_cancel_request(sulfur_input_context *context, input_clipboard_request *request)
{
    if (context->clipboard_backend != NULL)
        context->clipboard_backend->cancel(context->clipboard_backend_user, request->id);
    return clipboard_complete(context, request, SULFUR_INPUT_CLIPBOARD_CANCELLED, SULFUR_STATUS_SUCCESS);
}

static void clipboard_cancel_all(sulfur_input_context *context)
{
    for (size_t i = 0U; i < context->clipboard_request_count; ++i)
        if (context->clipboard_requests[i].status == SULFUR_INPUT_CLIPBOARD_PENDING)
            (void)clipboard_cancel_request(context, &context->clipboard_requests[i]);
}

sulfur_status sulfur_input_clipboard_attach(sulfur_input_context *context,
    const sulfur_input_clipboard_backend *backend, void *user)
{
    if (context == NULL || backend == NULL || !owner_thread(context)) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (context->clipboard_backend != NULL) return SULFUR_STATUS_RESOURCE_BUSY;
    context->clipboard_backend = backend;
    context->clipboard_backend_user = user;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_input_clipboard_detach(sulfur_input_context *context)
{
    if (context->clipboard_backend == NULL) return;
    clipboard_cancel_all(context);
    clipboard_select(context, 0U, NULL, false);
    context->clipboard_backend = NULL;
    context->clipboard_backend_user = NULL;
}

sulfur_status sulfur_input_clipboard_offer(sulfur_input_context *context,
    uint64_t window_id, const sulfur_input_clipboard_data *formats,
    size_t format_count, const char *mime_type,
    const void *data, size_t size)
{
    if (context == NULL || !owner_thread(context) ||
        ((formats == NULL) != (format_count == 0U)) ||
        (formats == NULL && (mime_type == NULL || (data == NULL && size != 0U))))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_input_clipboard_data single = {.mime_type = mime_type, .data = data, .size = size};
    if (formats == NULL) {
        formats = &single;
        format_count = 1U;
    }
    if (format_count > context->clipboard_simultaneous_limit) return SULFUR_STATUS_INVALID_RANGE;
    size_t retained = clipboard_retained(context);
    for (size_t i = 0U; i < format_count; ++i) {
        const sulfur_input_clipboard_data *format = &formats[i];
        if (format->mime_type == NULL || (format->data == NULL && format->size != 0U) ||
            format->size > context->clipboard_payload_limit)
            return SULFUR_STATUS_INVALID_ARGUMENT;
        if (format->size > SIZE_MAX - retained || retained + format->size > context->clipboard_retained_limit)
            return SULFUR_STATUS_INVALID_RANGE;
        retained += format->size;
    }
    sulfur_input_clipboard_selection *selection =
        sulfur_input_clipboard_selection_create(formats, format_count);
    if (selection == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_status status = context->clipboard_backend == NULL ? SULFUR_STATUS_SUCCESS
        : context->clipboard_backend->offer(context->clipboard_backend_user, selection);
    if (status == SULFUR_STATUS_SUCCESS) clipboard_select(context, window_id, selection, true);
    sulfur_input_clipboard_selection_release(selection);
    return status;
}

sulfur_status sulfur_input_clipboard_clear(sulfur_input_context *context,
                                          uint64_t window_id)
{
    if (context == NULL || !owner_thread(context)) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (!context->clipboard_owned) return SULFUR_STATUS_SUCCESS;
    if (context->clipboard_backend != NULL)
        context->clipboard_backend->clear(context->clipboard_backend_user);
    clipboard_select(context, window_id, NULL, false);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_input_clipboard_request(sulfur_input_context *context,
    uint64_t window_id, const char *mime_type,
    sulfur_input_clipboard_request_id *request_id)
{
    if (context == NULL || mime_type == NULL || request_id == NULL || !owner_thread(context))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_input_clipboard_selection *selection = context->clipboard_selection;
    if (selection == NULL) return SULFUR_STATUS_RESOURCE_BUSY;
    size_t pending = 0U;
    for (size_t i = 0U; i < context->clipboard_request_count; ++i)
        if (context->clipboard_requests[i].status == SULFUR_INPUT_CLIPBOARD_PENDING) ++pending;
    if (pending >= context->clipboard_simultaneous_limit) return SULFUR_STATUS_RESOURCE_BUSY;
    const sulfur_input_clipboard_data *format = NULL;
    for (size_t i = 0U; i < selection->count; ++i)
        if (strcmp(selection->formats[i].mime_type, mime_type) == 0) format = &selection->formats[i];
    if (format == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (!context->clipboard_owned && context->loop == NULL) return SULFUR_STATUS_RESOURCE_BUSY;
    if (context->clipboard_request_count == context->clipboard_request_capacity) {
        size_t capacity = context->clipboard_request_capacity == 0U ? 4U : context->clipboard_request_capacity * 2U;
        input_clipboard_request *grown = realloc(context->clipboard_requests, capacity * sizeof(*grown));
        if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        context->clipboard_requests = grown;
        context->clipboard_request_capacity = capacity;
    }
    sulfur_input_clipboard_request_id id = context->next_clipboard_request_id++;
    input_clipboard_request *request = &context->clipboard_requests[context->clipboard_request_count];
    *request = (input_clipboard_request){.id = id, .window_id = window_id,
        .mime_type = strdup(mime_type), .status = SULFUR_INPUT_CLIPBOARD_PENDING};
    if (request->mime_type == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    ++context->clipboard_request_count;
    if (context->clipboard_owned) {
        *request_id = id;
        request->status = SULFUR_INPUT_CLIPBOARD_COMPLETE;
        const sulfur_input_clipboard_event event = {.kind = SULFUR_INPUT_CLIPBOARD_DATA_COMPLETE,
            .request_id = id, .window_id = window_id, .mime_type = mime_type,
            .data = format->data, .size = format->size, .status = SULFUR_STATUS_SUCCESS,
            .monotonic_ns = monotonic_now()};
        return context->events == NULL ? SULFUR_STATUS_SUCCESS
            : sulfur_event_enqueue(context->events, &sulfur_input_clipboard_event_type, &event);
    }
    /* Read the clock before arming the timer so the deadline has passed when it fires. */
    const uint64_t now = sulfur_event_loop_now_nanoseconds(context->loop);
    const uint64_t timeout = context->clipboard_timeout_ns;
    request->deadline = now > UINT64_MAX - timeout ? UINT64_MAX : now + timeout;
    sulfur_status status = sulfur_event_loop_after(context->loop, timeout, clipboard_expire, context,
        &request->timer);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = context->clipboard_backend->request(context->clipboard_backend_user, id, mime_type);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        if (request->timer != 0U) (void)sulfur_event_loop_cancel_timer(context->loop, request->timer);
        free(request->mime_type);
        --context->clipboard_request_count;
        return status;
    }
    *request_id = id;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_input_clipboard_cancel(sulfur_input_context *context,
    sulfur_input_clipboard_request_id request_id)
{
    if (context == NULL || !owner_thread(context)) return SULFUR_STATUS_INVALID_ARGUMENT;
    input_clipboard_request *request = find_pending_request(context, request_id);
    return request == NULL ? SULFUR_STATUS_INVALID_ARGUMENT : clipboard_cancel_request(context, request);
}

sulfur_status sulfur_input_clipboard_query(const sulfur_input_context *context,
    uint64_t window_id, bool *available,
    const char **mime_types, size_t mime_capacity, size_t *mime_count)
{
    (void)window_id;
    if (context == NULL || available == NULL || mime_count == NULL || !owner_thread(context))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_input_clipboard_selection *selection = context->clipboard_selection;
    *available = selection != NULL;
    *mime_count = selection == NULL ? 0U : selection->count;
    if (mime_types != NULL)
        for (size_t i = 0U; i < *mime_count && i < mime_capacity; ++i)
            mime_types[i] = selection->formats[i].mime_type;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_input_clipboard_get_status(const sulfur_input_context *context,
    sulfur_input_clipboard_request_id request_id,
    sulfur_input_clipboard_status *status)
{
    if (context == NULL || status == NULL || !owner_thread(context)) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (size_t i = 0U; i < context->clipboard_request_count; ++i)
        if (context->clipboard_requests[i].id == request_id) {
            *status = context->clipboard_requests[i].status;
            return SULFUR_STATUS_SUCCESS;
        }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

static sulfur_status copy_input_event(void *destination, const void *source, void *user)
{
    (void)user;
    const sulfur_input_event *from = source;
    sulfur_input_event *to = destination;
    *to = *from;
    to->text = NULL;
    to->native_data = NULL;
    if (from->text != NULL) {
        to->text = strdup(from->text);
        if (to->text == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (from->native_size != 0U) {
        if (from->native_data == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
        void *copy = malloc(from->native_size);
        if (copy == NULL) { free((void *)to->text); return SULFUR_STATUS_ALLOCATION_FAILED; }
        memcpy(copy, from->native_data, from->native_size);
        to->native_data = copy;
    }
    return SULFUR_STATUS_SUCCESS;
}

static void destroy_input_event(void *payload, void *user)
{
    (void)user;
    sulfur_input_event *event = payload;
    free((void *)event->text);
    free((void *)event->native_data);
}

const sulfur_event_type sulfur_input_event_type = {
    .size = sizeof(sulfur_input_event),
    .copy = copy_input_event,
    .destroy = destroy_input_event,
};
