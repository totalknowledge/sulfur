#define _POSIX_C_SOURCE 200809L

#include <sulfur/input.h>

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct input_device {
    sulfur_input_device_info info;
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
    bool wayland_initialized;
};

static sulfur_status copy_event(void *destination, const void *source, void *user)
{
    (void)user;
    const sulfur_input_event *from = source;
    sulfur_input_event *to = destination;
    *to = *from;
    to->text = NULL;
    to->native_data = NULL;
    if (from->text != NULL) {
        to->text = strdup(from->text);
        if (to->text == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    if (from->native_size != 0U) {
        if (from->native_data == NULL) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        void *data = malloc(from->native_size);
        if (data == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        memcpy(data, from->native_data, from->native_size);
        to->native_data = data;
    }
    return SULFUR_STATUS_SUCCESS;
}

static void destroy_event(void *payload, void *user)
{
    (void)user;
    sulfur_input_event *event = payload;
    free((void *)event->text);
    free((void *)event->native_data);
}

const sulfur_event_type sulfur_input_event_type = {
    .size = sizeof(sulfur_input_event),
    .copy = copy_event,
    .destroy = destroy_event,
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
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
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
    context->loop = NULL;
    context->events = NULL;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_input_backend_available(sulfur_input_backend backend,
                                              bool *available)
{
    if (available == NULL || backend < SULFUR_INPUT_BACKEND_APPLICATION ||
        backend > SULFUR_INPUT_BACKEND_EVDEV) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *available = backend == SULFUR_INPUT_BACKEND_APPLICATION ||
                 backend == SULFUR_INPUT_BACKEND_WAYLAND;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_input_backend_initialize(sulfur_input_context *context,
                                               sulfur_input_backend backend)
{
    if (context == NULL || !owner_thread(context)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (backend != SULFUR_INPUT_BACKEND_APPLICATION && backend != SULFUR_INPUT_BACKEND_WAYLAND) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    bool *initialized = backend == SULFUR_INPUT_BACKEND_APPLICATION
        ? &context->application_initialized : &context->wayland_initialized;
    if (*initialized) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    *initialized = true;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_input_device_register(sulfur_input_context *context,
    const sulfur_input_device_info *info, const sulfur_input_control *controls,
    size_t control_count, sulfur_input_device_id *device_id)
{
    if (context == NULL || info == NULL || device_id == NULL ||
        (control_count != 0U && controls == NULL) || !owner_thread(context)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!((info->backend == SULFUR_INPUT_BACKEND_APPLICATION && context->application_initialized) ||
          (info->backend == SULFUR_INPUT_BACKEND_WAYLAND && context->wayland_initialized))) {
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
                                     size_t index, sulfur_input_device_info *info)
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
    sulfur_input_device_id device_id, sulfur_input_device_info *info)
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
