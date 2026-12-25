#include "audio_internal.h"

#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#ifdef __linux__
#include <dlfcn.h>

#define SULFUR_AUDIO_STRINGIFY_VALUE(n) #n
#define SULFUR_AUDIO_STRINGIFY(n) SULFUR_AUDIO_STRINGIFY_VALUE(n)
extern const sulfur_audio_backend *sulfur_audio_pipewire_backend(void) __attribute__((weak));
#endif
#ifdef _WIN32
extern const sulfur_audio_backend *sulfur_audio_wasapi_backend(void);
#endif

#define AUDIO_DIRECTIONS (SULFUR_AUDIO_DEVICE_PLAYBACK | SULFUR_AUDIO_DEVICE_CAPTURE)

typedef struct audio_device {
    sulfur_audio_device_id id;
    char *name;
    char *description;
    uint32_t directions;
    uint32_t default_directions;
} audio_device;

typedef struct audio_device_list {
    audio_device *devices;
    size_t count;
    size_t capacity;
} audio_device_list;

typedef struct audio_event_queue {
    sulfur_audio_device_event *events;
    size_t first;
    size_t count;
    size_t capacity;
} audio_event_queue;

struct sulfur_audio_context {
    const sulfur_audio_backend *backend;
    void *backend_state;
    void *backend_module;
    audio_device_list devices;
    audio_event_queue device_events;
    atomic_bool devices_changed;
    sulfur_audio_stream *streams;
};

struct sulfur_audio_stream {
    sulfur_audio_context *context;
    sulfur_audio_stream *next;
    void *backend_stream;
    uint32_t direction;
    sulfur_audio_device_id device;
    bool running;
    atomic_bool disconnected;
    atomic_uint_least32_t gain_bits;
    sulfur_audio_buffer *queue;
    sulfur_audio_buffer_view storage;
    size_t capacity;
    atomic_uint_least64_t read_position;
    atomic_uint_least64_t write_position;
    atomic_uint_least64_t timing_sequence;
    atomic_uint_least64_t timed_frame;
    atomic_uint_least64_t timed_ns;
    atomic_uint_least64_t dropped_frames;
};

#define NANOSECONDS 1000000000U

static void device_list_clear(audio_device_list *list)
{
    for (size_t index = 0U; index < list->count; index++) {
        free(list->devices[index].name);
        free(list->devices[index].description);
    }
    free(list->devices);
    *list = (audio_device_list){0};
}

static char *copy_string(const char *text)
{
    size_t size = strlen(text) + 1U;
    char *copy = malloc(size);
    if (copy != NULL) {
        memcpy(copy, text, size);
    }
    return copy;
}

static sulfur_status device_list_append(void *target, const sulfur_audio_device_information *info)
{
    audio_device_list *list = target;
    if (info == NULL || info->id == SULFUR_AUDIO_DEFAULT_DEVICE || info->name == NULL || info->directions == 0U ||
        (info->directions & ~(uint32_t)AUDIO_DIRECTIONS) != 0U ||
        (info->default_directions & ~info->directions) != 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t index = 0U; index < list->count; index++) {
        if (list->devices[index].id == info->id) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (list->count == list->capacity) {
        size_t capacity = list->capacity == 0U ? 8U : list->capacity * 2U;
        if (capacity > SIZE_MAX / sizeof(*list->devices)) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        audio_device *devices = realloc(list->devices, capacity * sizeof(*devices));
        if (devices == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        list->devices = devices;
        list->capacity = capacity;
    }
    char *name = copy_string(info->name);
    char *description = copy_string(info->description != NULL ? info->description : info->name);
    if (name == NULL || description == NULL) {
        free(name);
        free(description);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    list->devices[list->count++] = (audio_device){
        .id = info->id,
        .name = name,
        .description = description,
        .directions = info->directions,
        .default_directions = info->default_directions,
    };
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_audio_device_information device_info(const audio_device *device)
{
    return (sulfur_audio_device_information){
        .id = device->id,
        .name = device->name,
        .description = device->description,
        .directions = device->directions,
        .default_directions = device->default_directions,
    };
}

sulfur_status sulfur_audio_context_create(sulfur_audio_context **context)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *context = calloc(1, sizeof(**context));
    if (*context == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    atomic_init(&(*context)->devices_changed, false);
    return SULFUR_STATUS_SUCCESS;
}

static void devices_changed(void *target)
{
    sulfur_audio_context *context = target;
    atomic_store_explicit(&context->devices_changed, true, memory_order_release);
}

static void event_queue_clear(audio_event_queue *queue)
{
    free(queue->events);
    *queue = (audio_event_queue){0};
}

void sulfur_audio_context_destroy(sulfur_audio_context *context)
{
    if (context == NULL) {
        return;
    }
    sulfur_audio_backend_shutdown(context);
    free(context);
}

sulfur_status sulfur_audio_backend_initialize(sulfur_audio_context *context,
                                               const sulfur_audio_backend *backend)
{
    if (context == NULL || backend == NULL || backend->initialize == NULL || backend->shutdown == NULL ||
        backend->enumerate_devices == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    bool streams = backend->open_playback != NULL || backend->open_capture != NULL;
    if (streams != (backend->start_stream != NULL) || streams != (backend->stop_stream != NULL) ||
        streams != (backend->close_stream != NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (context->backend != NULL) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    void *state = NULL;
    sulfur_status status = backend->initialize(backend->user, &state);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    atomic_store_explicit(&context->devices_changed, false, memory_order_relaxed);
    if (backend->watch_devices != NULL) {
        status = backend->watch_devices(state, devices_changed, context);
        if (status != SULFUR_STATUS_SUCCESS) {
            backend->shutdown(state);
            return status;
        }
    }
    context->backend = backend;
    context->backend_state = state;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status initialize_default_backend(sulfur_audio_context *context)
{
#ifdef __linux__
    if (sulfur_audio_pipewire_backend != NULL) {
        return sulfur_audio_backend_initialize(context, sulfur_audio_pipewire_backend());
    }

    void *module = dlopen("libsulfur-audio-pipewire.so." SULFUR_AUDIO_STRINGIFY(SULFUR_AUDIO_BACKEND_ABI),
        RTLD_NOW | RTLD_LOCAL);
    if (module != NULL) {
        const sulfur_audio_backend *(*backend)(void);
        void *symbol = dlsym(module, "sulfur_audio_pipewire_backend");
        static_assert(sizeof(backend) == sizeof(symbol));
        memcpy(&backend, &symbol, sizeof(backend));
        const sulfur_status status = symbol != NULL ? sulfur_audio_backend_initialize(context, backend()) :
            SULFUR_STATUS_UNSUPPORTED;
        if (status == SULFUR_STATUS_SUCCESS) {
            context->backend_module = module;
        } else {
            (void)dlclose(module);
        }
        return status;
    }
#elif defined(_WIN32)
    return sulfur_audio_backend_initialize(context, sulfur_audio_wasapi_backend());
#else
    (void)context;
#endif
    return SULFUR_STATUS_UNSUPPORTED;
}

sulfur_status sulfur_audio_backend_shutdown(sulfur_audio_context *context)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    while (context->streams != NULL) {
        sulfur_audio_stream_destroy(context->streams);
    }
    device_list_clear(&context->devices);
    event_queue_clear(&context->device_events);
    atomic_store_explicit(&context->devices_changed, false, memory_order_relaxed);
    if (context->backend == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    context->backend->shutdown(context->backend_state);
    context->backend = NULL;
    context->backend_state = NULL;
#ifdef __linux__
    if (context->backend_module != NULL) {
        (void)dlclose(context->backend_module);
        context->backend_module = NULL;
    }
#endif
    return SULFUR_STATUS_SUCCESS;
}

const sulfur_audio_backend *sulfur_audio_context_backend(const sulfur_audio_context *context)
{
    return context == NULL ? NULL : context->backend;
}

static const audio_device *find_device(const audio_device_list *list, sulfur_audio_device_id id)
{
    for (size_t index = 0U; index < list->count; index++) {
        if (list->devices[index].id == id) {
            return &list->devices[index];
        }
    }
    return NULL;
}

static sulfur_audio_device_id default_device(const audio_device_list *list, uint32_t direction)
{
    for (size_t index = 0U; index < list->count; index++) {
        if ((list->devices[index].default_directions & direction) != 0U) {
            return list->devices[index].id;
        }
    }
    return SULFUR_AUDIO_DEFAULT_DEVICE;
}

static sulfur_status queue_event(audio_event_queue *queue, sulfur_audio_device_event_type type,
                                 sulfur_audio_device_id device, uint32_t directions)
{
    if (queue->first + queue->count == queue->capacity) {
        if (queue->first > 0U) {
            memmove(queue->events, &queue->events[queue->first], queue->count * sizeof(*queue->events));
            queue->first = 0U;
        } else {
            size_t capacity = queue->capacity == 0U ? 8U : queue->capacity * 2U;
            if (capacity > SIZE_MAX / sizeof(*queue->events)) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            sulfur_audio_device_event *events = realloc(queue->events, capacity * sizeof(*events));
            if (events == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            queue->events = events;
            queue->capacity = capacity;
        }
    }
    queue->events[queue->first + queue->count++] =
        (sulfur_audio_device_event){.type = type, .device = device, .directions = directions};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status queue_device_changes(audio_event_queue *queue, const audio_device_list *previous,
                                          const audio_device_list *current)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t index = 0U; status == SULFUR_STATUS_SUCCESS && index < previous->count; index++) {
        const audio_device *device = &previous->devices[index];
        if (find_device(current, device->id) == NULL) {
            status = queue_event(queue, SULFUR_AUDIO_DEVICE_REMOVED, device->id, device->directions);
        }
    }
    for (size_t index = 0U; status == SULFUR_STATUS_SUCCESS && index < current->count; index++) {
        const audio_device *device = &current->devices[index];
        if (find_device(previous, device->id) == NULL) {
            status = queue_event(queue, SULFUR_AUDIO_DEVICE_ADDED, device->id, device->directions);
        }
    }
    sulfur_audio_device_id playback = default_device(current, SULFUR_AUDIO_DEVICE_PLAYBACK);
    sulfur_audio_device_id capture = default_device(current, SULFUR_AUDIO_DEVICE_CAPTURE);
    bool playback_changed = playback != default_device(previous, SULFUR_AUDIO_DEVICE_PLAYBACK);
    bool capture_changed = capture != default_device(previous, SULFUR_AUDIO_DEVICE_CAPTURE);
    if (status == SULFUR_STATUS_SUCCESS && playback_changed && capture_changed && playback == capture) {
        return queue_event(queue, SULFUR_AUDIO_DEVICE_DEFAULT_CHANGED, playback,
                           SULFUR_AUDIO_DEVICE_PLAYBACK | SULFUR_AUDIO_DEVICE_CAPTURE);
    }
    if (status == SULFUR_STATUS_SUCCESS && playback_changed) {
        status = queue_event(queue, SULFUR_AUDIO_DEVICE_DEFAULT_CHANGED, playback, SULFUR_AUDIO_DEVICE_PLAYBACK);
    }
    if (status == SULFUR_STATUS_SUCCESS && capture_changed) {
        status = queue_event(queue, SULFUR_AUDIO_DEVICE_DEFAULT_CHANGED, capture, SULFUR_AUDIO_DEVICE_CAPTURE);
    }
    return status;
}

static void mark_lost_streams(sulfur_audio_context *context)
{
    for (sulfur_audio_stream *stream = context->streams; stream != NULL; stream = stream->next) {
        const audio_device *device = find_device(&context->devices, stream->device);
        if (stream->device != SULFUR_AUDIO_DEFAULT_DEVICE &&
            (device == NULL || (device->directions & stream->direction) == 0U)) {
            atomic_store_explicit(&stream->disconnected, true, memory_order_release);
        }
    }
}

sulfur_status sulfur_audio_device_refresh(sulfur_audio_context *context)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (context->backend == NULL) {
        device_list_clear(&context->devices);
        return SULFUR_STATUS_SUCCESS;
    }
    atomic_store_explicit(&context->devices_changed, false, memory_order_relaxed);
    audio_device_list refreshed = {0};
    sulfur_status status = context->backend->enumerate_devices(context->backend_state, device_list_append,
                                                               &refreshed);
    audio_event_queue events = context->device_events;
    size_t queued = events.count;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = queue_device_changes(&events, &context->devices, &refreshed);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        events.count = queued;
        context->device_events = events;
        device_list_clear(&refreshed);
        atomic_store_explicit(&context->devices_changed, true, memory_order_relaxed);
        return status;
    }
    context->device_events = events;
    device_list_clear(&context->devices);
    context->devices = refreshed;
    mark_lost_streams(context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_device_poll_event(sulfur_audio_context *context, sulfur_audio_device_event *event,
                                             bool *available)
{
    if (available != NULL) {
        *available = false;
    }
    if (context == NULL || event == NULL || available == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (atomic_load_explicit(&context->devices_changed, memory_order_acquire)) {
        sulfur_status status = sulfur_audio_device_refresh(context);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    audio_event_queue *queue = &context->device_events;
    if (queue->count == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    *event = queue->events[queue->first++];
    if (--queue->count == 0U) {
        queue->first = 0U;
    }
    *available = true;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_device_count(const sulfur_audio_context *context, size_t *count)
{
    if (context == NULL || count == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *count = context->devices.count;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_device_at(const sulfur_audio_context *context, size_t index,
                                     sulfur_audio_device_information *info)
{
    if (context == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (index >= context->devices.count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *info = device_info(&context->devices.devices[index]);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_device_get(const sulfur_audio_context *context,
                                      sulfur_audio_device_id device_id,
                                      sulfur_audio_device_information *info)
{
    if (context == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t index = 0U; index < context->devices.count; index++) {
        if (context->devices.devices[index].id == device_id) {
            *info = device_info(&context->devices.devices[index]);
            return SULFUR_STATUS_SUCCESS;
        }
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

static sulfur_status queue_copy(const sulfur_audio_stream *stream, const sulfur_audio_buffer_view *view,
                                uint64_t position, size_t frames, bool into_queue)
{
    size_t done = 0U;
    while (done < frames) {
        size_t start = (size_t)((position + done) % stream->capacity);
        size_t count = frames - done;
        if (count > stream->capacity - start) {
            count = stream->capacity - start;
        }
        sulfur_audio_buffer_view ring;
        sulfur_audio_buffer_view other;
        sulfur_status status = sulfur_audio_buffer_view_slice(&stream->storage, start, count, &ring);
        if (status == SULFUR_STATUS_SUCCESS && view == NULL) {
            status = sulfur_audio_buffer_view_silence(&ring);
        } else if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_audio_buffer_view_slice(view, done, count, &other);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = into_queue ? sulfur_audio_buffer_view_convert(&other, &ring)
                                    : sulfur_audio_buffer_view_convert(&ring, &other);
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        done += count;
    }
    return SULFUR_STATUS_SUCCESS;
}

static void publish_timing(sulfur_audio_stream *stream, uint64_t frame, uint64_t presentation_ns)
{
    uint64_t sequence = atomic_load_explicit(&stream->timing_sequence, memory_order_relaxed);
    atomic_store_explicit(&stream->timing_sequence, sequence + 1U, memory_order_relaxed);
    atomic_thread_fence(memory_order_release);
    atomic_store_explicit(&stream->timed_frame, frame, memory_order_relaxed);
    atomic_store_explicit(&stream->timed_ns, presentation_ns, memory_order_relaxed);
    atomic_store_explicit(&stream->timing_sequence, sequence + 2U, memory_order_release);
}

static uint32_t gain_bits(float gain)
{
    static_assert(sizeof(float) == sizeof(uint32_t));
    uint32_t bits;
    memcpy(&bits, &gain, sizeof(bits));
    return bits;
}

sulfur_status sulfur_audio_playback_set_gain(sulfur_audio_stream *stream, float gain)
{
    if (!stream || stream->direction != SULFUR_AUDIO_DEVICE_PLAYBACK || !isfinite(gain) || gain < 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    atomic_store_explicit(&stream->gain_bits, gain_bits(gain), memory_order_relaxed);
    return SULFUR_STATUS_SUCCESS;
}

static void stream_render(void *target, const sulfur_audio_buffer_view *destination, uint64_t presentation_ns)
{
    sulfur_audio_stream *stream = target;
    uint64_t read_position = atomic_load_explicit(&stream->read_position, memory_order_relaxed);
    uint64_t write_position = atomic_load_explicit(&stream->write_position, memory_order_acquire);
    size_t frames = 0U;
    if (write_position > read_position) {
        frames = write_position - read_position < destination->frames ? (size_t)(write_position - read_position)
                                                                       : destination->frames;
    }
    uint32_t bits = atomic_load_explicit(&stream->gain_bits, memory_order_relaxed);
    float gain;
    memcpy(&gain, &bits, sizeof(gain));
    if (gain == 0.0f) {
        frames = 0U;
    }
    if (frames > 0U && queue_copy(stream, destination, read_position, frames, false) != SULFUR_STATUS_SUCCESS) {
        frames = 0U;
    }
    if (frames < destination->frames) {
        sulfur_audio_buffer_view rest;
        if (sulfur_audio_buffer_view_slice(destination, frames, destination->frames - frames, &rest) ==
            SULFUR_STATUS_SUCCESS) {
            sulfur_audio_buffer_view_silence(&rest);
        }
    }
    if (presentation_ns != 0U) {
        publish_timing(stream, read_position, presentation_ns);
    }
    if (frames > 0U && gain != 1.0f) {
        sulfur_audio_buffer_view audible = *destination;
        audible.frames = frames;
        sulfur_audio_apply_buffer_gain(&audible, gain);
    }
    atomic_store_explicit(&stream->read_position, read_position + destination->frames, memory_order_release);
}

static void stream_capture(void *target, const sulfur_audio_buffer_view *source, uint64_t capture_ns)
{
    sulfur_audio_stream *stream = target;
    uint64_t write_position = atomic_load_explicit(&stream->write_position, memory_order_relaxed);
    uint64_t read_position = atomic_load_explicit(&stream->read_position, memory_order_acquire);
    size_t space = stream->capacity - (size_t)(write_position - read_position);
    size_t frames = source->frames < space ? source->frames : space;
    if (frames > 0U && queue_copy(stream, source, write_position, frames, true) != SULFUR_STATUS_SUCCESS) {
        frames = 0U;
    }
    if (frames < source->frames) {
        atomic_fetch_add_explicit(&stream->dropped_frames, source->frames - frames, memory_order_relaxed);
    }
    if (capture_ns != 0U && frames > 0U) {
        publish_timing(stream, write_position, capture_ns);
    }
    atomic_store_explicit(&stream->write_position, write_position + frames, memory_order_release);
}

static bool device_available(const sulfur_audio_context *context, sulfur_audio_device_id device, uint32_t direction)
{
    if (device == SULFUR_AUDIO_DEFAULT_DEVICE) {
        return true;
    }
    sulfur_audio_device_information info;
    return sulfur_audio_device_get(context, device, &info) == SULFUR_STATUS_SUCCESS &&
           (info.directions & direction) != 0U;
}

static void stream_lost(void *target);

static sulfur_status open_backend_stream(sulfur_audio_stream *stream)
{
    const sulfur_audio_backend *backend = stream->context->backend;
    void *state = stream->context->backend_state;
    if (stream->direction == SULFUR_AUDIO_DEVICE_CAPTURE) {
        const sulfur_audio_capture_description desc = {
            .device = stream->device, .format = stream->storage.format, .queue_frames = stream->capacity};
        return backend->open_capture(state, &desc, stream_capture, stream_lost, stream, &stream->backend_stream);
    }
    const sulfur_audio_playback_description desc = {
        .device = stream->device, .format = stream->storage.format, .queue_frames = stream->capacity};
    return backend->open_playback(state, &desc, stream_render, stream_lost, stream, &stream->backend_stream);
}

static sulfur_status open_stream(sulfur_audio_context *context, uint32_t direction, sulfur_audio_device_id device,
                                 const sulfur_audio_format *format, size_t queue_frames, sulfur_audio_stream **stream)
{
    if (stream != NULL) {
        *stream = NULL;
    }
    if (context == NULL || stream == NULL || queue_frames == 0U ||
        sulfur_audio_format_validate(format) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (context->backend == NULL) {
        sulfur_status status = initialize_default_backend(context);
        if (status == SULFUR_STATUS_SUCCESS && device != SULFUR_AUDIO_DEFAULT_DEVICE) {
            status = sulfur_audio_device_refresh(context);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    if (!device_available(context, device, direction)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const bool capture = direction == SULFUR_AUDIO_DEVICE_CAPTURE;
    if (capture ? context->backend->open_capture == NULL : context->backend->open_playback == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_audio_stream *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = sulfur_audio_buffer_create(format, queue_frames, &created->queue);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_buffer_get_view(created->queue, &created->storage);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        created->capacity = queue_frames;
        created->direction = direction;
        created->device = device;
        atomic_init(&created->disconnected, false);
        atomic_init(&created->gain_bits, gain_bits(1.0f));
        atomic_init(&created->read_position, 0U);
        atomic_init(&created->write_position, 0U);
        atomic_init(&created->timing_sequence, 0U);
        atomic_init(&created->timed_frame, 0U);
        atomic_init(&created->timed_ns, 0U);
        atomic_init(&created->dropped_frames, 0U);
        created->context = context;
        status = open_backend_stream(created);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_audio_buffer_destroy(created->queue);
        free(created);
        return status;
    }
    created->next = context->streams;
    context->streams = created;
    *stream = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_playback_create(sulfur_audio_context *context,
                                           const sulfur_audio_playback_description *desc,
                                           sulfur_audio_stream **stream)
{
    if (desc == NULL) {
        if (stream != NULL) {
            *stream = NULL;
        }
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return open_stream(context, SULFUR_AUDIO_DEVICE_PLAYBACK, desc->device, &desc->format, desc->queue_frames,
                       stream);
}

sulfur_status sulfur_audio_capture_create(sulfur_audio_context *context, const sulfur_audio_capture_description *desc,
                                          sulfur_audio_stream **stream)
{
    if (desc == NULL) {
        if (stream != NULL) {
            *stream = NULL;
        }
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return open_stream(context, SULFUR_AUDIO_DEVICE_CAPTURE, desc->device, &desc->format, desc->queue_frames,
                       stream);
}

void sulfur_audio_stream_destroy(sulfur_audio_stream *stream)
{
    if (stream == NULL) {
        return;
    }
    sulfur_audio_context *context = stream->context;
    if (stream->backend_stream != NULL) {
        context->backend->close_stream(stream->backend_stream);
    }
    for (sulfur_audio_stream **link = &context->streams; *link != NULL; link = &(*link)->next) {
        if (*link == stream) {
            *link = stream->next;
            break;
        }
    }
    sulfur_audio_buffer_destroy(stream->queue);
    free(stream);
}

static sulfur_status set_running(sulfur_audio_stream *stream, bool running)
{
    if (stream == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (stream->backend_stream != NULL) {
        const sulfur_audio_backend *backend = stream->context->backend;
        sulfur_status status = running ? backend->start_stream(stream->backend_stream)
                                       : backend->stop_stream(stream->backend_stream);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    stream->running = running;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_stream_start(sulfur_audio_stream *stream)
{
    return set_running(stream, true);
}

sulfur_status sulfur_audio_stream_stop(sulfur_audio_stream *stream)
{
    return set_running(stream, false);
}

sulfur_status sulfur_audio_stream_get_state(const sulfur_audio_stream *stream, sulfur_audio_stream_state *state)
{
    if (stream == NULL || state == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (atomic_load_explicit(&stream->disconnected, memory_order_acquire)) {
        *state = SULFUR_AUDIO_STREAM_DISCONNECTED;
    } else {
        *state = stream->running ? SULFUR_AUDIO_STREAM_RUNNING : SULFUR_AUDIO_STREAM_STOPPED;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_stream_get_device(const sulfur_audio_stream *stream, sulfur_audio_device_id *device)
{
    if (stream == NULL || device == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *device = stream->device;
    return SULFUR_STATUS_SUCCESS;
}

static void stream_lost(void *target)
{
    sulfur_audio_stream *stream = target;
    atomic_store_explicit(&stream->disconnected, true, memory_order_release);
}

sulfur_status sulfur_audio_stream_reconnect(sulfur_audio_stream *stream, sulfur_audio_device_id device)
{
    if (stream == NULL || !device_available(stream->context, device, stream->direction)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_audio_backend *backend = stream->context->backend;
    if (stream->backend_stream != NULL) {
        backend->close_stream(stream->backend_stream);
        stream->backend_stream = NULL;
    }
    stream->device = device;
    atomic_store_explicit(&stream->disconnected, false, memory_order_release);
    sulfur_status status = open_backend_stream(stream);
    if (status != SULFUR_STATUS_SUCCESS) {
        stream->backend_stream = NULL;
        atomic_store_explicit(&stream->disconnected, true, memory_order_release);
        return status;
    }
    if (stream->running) {
        status = backend->start_stream(stream->backend_stream);
        if (status != SULFUR_STATUS_SUCCESS) {
            stream->running = false;
        }
    }
    return status;
}

sulfur_status sulfur_audio_stream_get_format(const sulfur_audio_stream *stream, sulfur_audio_format *format)
{
    if (stream == NULL || format == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *format = stream->storage.format;
    return SULFUR_STATUS_SUCCESS;
}

static bool stream_accepts_view(const sulfur_audio_stream *stream, const sulfur_audio_buffer_view *view)
{
    const sulfur_audio_format *format = &stream->storage.format;
    return view->format.sample_rate == format->sample_rate && view->format.channel_count == format->channel_count &&
           memcmp(view->format.channels, format->channels, format->channel_count * sizeof(format->channels[0])) == 0;
}

static uint64_t producer_position(const sulfur_audio_stream *stream, uint64_t *read_position)
{
    uint64_t write_position = atomic_load_explicit(&stream->write_position, memory_order_relaxed);
    *read_position = atomic_load_explicit(&stream->read_position, memory_order_acquire);
    return write_position > *read_position ? write_position : *read_position;
}

sulfur_status sulfur_audio_stream_writable(const sulfur_audio_stream *stream, size_t *frames)
{
    if (frames == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t frame;
    size_t queued;
    return sulfur_audio_playback_queue(stream, &frame, &queued, frames);
}

sulfur_status sulfur_audio_playback_queue(const sulfur_audio_stream *stream, uint64_t *frame,
                                          size_t *queued, size_t *writable)
{
    if (stream == NULL || stream->direction != SULFUR_AUDIO_DEVICE_PLAYBACK) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t read_position;
    *frame = producer_position(stream, &read_position);
    *queued = (size_t)(*frame - read_position);
    *writable = stream->capacity - *queued;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status queue_source(sulfur_audio_stream *stream, const sulfur_audio_buffer_view *source,
                                  bool scheduled, uint64_t frame, size_t *frames_consumed)
{
    if (frames_consumed != NULL) {
        *frames_consumed = 0U;
    }
    if (stream == NULL || source == NULL || frames_consumed == NULL ||
        stream->direction != SULFUR_AUDIO_DEVICE_PLAYBACK) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_audio_buffer_view_validate(source);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (!stream_accepts_view(stream, source)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    uint64_t read_position = 0U;
    uint64_t position = producer_position(stream, &read_position);
    size_t space = stream->capacity - (size_t)(position - read_position);
    size_t skipped = 0U;
    if (scheduled && frame < position) {
        skipped = position - frame < source->frames ? (size_t)(position - frame) : source->frames;
    } else if (scheduled && frame > position) {
        size_t gap = frame - position < space ? (size_t)(frame - position) : space;
        status = queue_copy(stream, NULL, position, gap, true);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        position += gap;
        space -= gap;
        if (position < frame) {
            atomic_store_explicit(&stream->write_position, position, memory_order_release);
            return SULFUR_STATUS_SUCCESS;
        }
    }
    size_t frames = source->frames - skipped < space ? source->frames - skipped : space;
    if (frames > 0U) {
        sulfur_audio_buffer_view remaining;
        status = sulfur_audio_buffer_view_slice(source, skipped, frames, &remaining);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = queue_copy(stream, &remaining, position, frames, true);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    atomic_store_explicit(&stream->write_position, position + frames, memory_order_release);
    *frames_consumed = skipped + frames;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_stream_write(sulfur_audio_stream *stream,
                                        const sulfur_audio_buffer_view *source, size_t *frames_written)
{
    return queue_source(stream, source, false, 0U, frames_written);
}

sulfur_status sulfur_audio_stream_write_at(sulfur_audio_stream *stream, const sulfur_audio_buffer_view *source,
                                           uint64_t frame, size_t *frames_consumed)
{
    return queue_source(stream, source, true, frame, frames_consumed);
}

sulfur_status sulfur_audio_stream_readable(const sulfur_audio_stream *stream, size_t *frames)
{
    if (stream == NULL || frames == NULL || stream->direction != SULFUR_AUDIO_DEVICE_CAPTURE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t read_position = atomic_load_explicit(&stream->read_position, memory_order_relaxed);
    uint64_t write_position = atomic_load_explicit(&stream->write_position, memory_order_acquire);
    *frames = (size_t)(write_position - read_position);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_stream_read(sulfur_audio_stream *stream, const sulfur_audio_buffer_view *destination,
                                       size_t *frames_read)
{
    if (frames_read != NULL) {
        *frames_read = 0U;
    }
    if (stream == NULL || destination == NULL || frames_read == NULL ||
        stream->direction != SULFUR_AUDIO_DEVICE_CAPTURE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_audio_buffer_view_validate(destination);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (!stream_accepts_view(stream, destination)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    uint64_t read_position = atomic_load_explicit(&stream->read_position, memory_order_relaxed);
    uint64_t write_position = atomic_load_explicit(&stream->write_position, memory_order_acquire);
    size_t available = (size_t)(write_position - read_position);
    size_t frames = destination->frames < available ? destination->frames : available;
    if (frames > 0U) {
        status = queue_copy(stream, destination, read_position, frames, false);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    atomic_store_explicit(&stream->read_position, read_position + frames, memory_order_release);
    *frames_read = frames;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_stream_get_clock(const sulfur_audio_stream *stream, sulfur_audio_clock *clock)
{
    if (stream == NULL || clock == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_clock result = {.sample_rate = stream->storage.format.sample_rate};
    uint64_t first;
    uint64_t second;
    do {
        first = atomic_load_explicit(&stream->timing_sequence, memory_order_acquire);
        result.frame = atomic_load_explicit(&stream->timed_frame, memory_order_relaxed);
        result.monotonic_ns = atomic_load_explicit(&stream->timed_ns, memory_order_relaxed);
        atomic_thread_fence(memory_order_acquire);
        second = atomic_load_explicit(&stream->timing_sequence, memory_order_relaxed);
    } while (first != second || (first & 1U) != 0U);
    result.timed = first != 0U;
    result.dropped_frames = atomic_load_explicit(&stream->dropped_frames, memory_order_relaxed);
    if (stream->direction == SULFUR_AUDIO_DEVICE_CAPTURE) {
        result.rendered_frames = atomic_load_explicit(&stream->write_position, memory_order_acquire);
        result.write_frame = atomic_load_explicit(&stream->read_position, memory_order_relaxed);
    } else {
        uint64_t read_position = 0U;
        result.write_frame = producer_position(stream, &read_position);
        result.rendered_frames = read_position;
    }
    *clock = result;
    return SULFUR_STATUS_SUCCESS;
}

static bool scale(uint64_t value, uint64_t numerator, uint64_t denominator, uint64_t *scaled)
{
    uint64_t whole = value / denominator;
    uint64_t fraction = value % denominator * numerator / denominator;
    if (whole > (UINT64_MAX - fraction) / numerator) {
        return false;
    }
    *scaled = whole * numerator + fraction;
    return true;
}

sulfur_status sulfur_audio_clock_frame_at(const sulfur_audio_clock *clock, uint64_t monotonic_ns, uint64_t *frame)
{
    if (clock == NULL || frame == NULL || clock->sample_rate == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!clock->timed) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (monotonic_ns >= clock->monotonic_ns) {
        uint64_t frames;
        if (!scale(monotonic_ns - clock->monotonic_ns, clock->sample_rate, NANOSECONDS, &frames) ||
            frames > UINT64_MAX - clock->frame) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        *frame = clock->frame + frames;
        return SULFUR_STATUS_SUCCESS;
    }
    uint64_t elapsed = clock->monotonic_ns - monotonic_ns;
    uint64_t frames;
    if (!scale(elapsed, clock->sample_rate, NANOSECONDS, &frames)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (elapsed % NANOSECONDS * clock->sample_rate % NANOSECONDS != 0U) {
        if (frames == UINT64_MAX) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        frames++;
    }
    if (frames > clock->frame) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *frame = clock->frame - frames;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_clock_time_at(const sulfur_audio_clock *clock, uint64_t frame, uint64_t *monotonic_ns)
{
    if (clock == NULL || monotonic_ns == NULL || clock->sample_rate == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!clock->timed) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (frame >= clock->frame) {
        uint64_t elapsed;
        if (!scale(frame - clock->frame, NANOSECONDS, clock->sample_rate, &elapsed) ||
            elapsed > UINT64_MAX - clock->monotonic_ns) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        *monotonic_ns = clock->monotonic_ns + elapsed;
        return SULFUR_STATUS_SUCCESS;
    }
    uint64_t elapsed;
    if (!scale(clock->frame - frame, NANOSECONDS, clock->sample_rate, &elapsed) || elapsed > clock->monotonic_ns) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *monotonic_ns = clock->monotonic_ns - elapsed;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_video_sync(const sulfur_audio_clock *clock, uint64_t audio_anchor_frame,
                                      uint64_t media_anchor_ns, uint64_t video_pts_ns, uint64_t video_duration_ns,
                                      uint64_t now_ns, sulfur_audio_video_sync_result *result)
{
    if (clock == NULL || clock->sample_rate == 0U || video_duration_ns == 0U || result == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!clock->timed) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    bool earlier = video_pts_ns < media_anchor_ns;
    uint64_t elapsed = earlier ? media_anchor_ns - video_pts_ns : video_pts_ns - media_anchor_ns;
    uint64_t frames;
    if (!scale(elapsed, clock->sample_rate, NANOSECONDS, &frames) ||
        frames > (earlier ? audio_anchor_frame : UINT64_MAX - audio_anchor_frame)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint64_t frame = earlier ? audio_anchor_frame - frames : audio_anchor_frame + frames;
    uint64_t presentation_ns;
    sulfur_status status = sulfur_audio_clock_time_at(clock, frame, &presentation_ns);
    if (status == SULFUR_STATUS_SUCCESS) {
        result->presentation_ns = presentation_ns;
        result->action = now_ns < presentation_ns ? SULFUR_AUDIO_VIDEO_HOLD :
            (now_ns - presentation_ns >= video_duration_ns ? SULFUR_AUDIO_VIDEO_DROP : SULFUR_AUDIO_VIDEO_PRESENT);
    }
    return status;
}

typedef struct offline_stream {
    atomic_bool started;
} offline_stream;

static sulfur_status offline_initialize(void *user, void **state)
{
    (void)user;
    *state = NULL;
    return SULFUR_STATUS_SUCCESS;
}

static void offline_shutdown(void *state)
{
    (void)state;
}

static sulfur_status offline_enumerate_devices(void *state, sulfur_audio_device_report_fn report, void *target)
{
    (void)state;
    (void)report;
    (void)target;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status offline_open(void **stream)
{
    offline_stream *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    atomic_init(&created->started, false);
    *stream = created;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status offline_open_playback(void *state, const sulfur_audio_playback_description *desc,
                                           sulfur_audio_render_fn render, sulfur_audio_stream_lost_fn lost,
                                           void *target, void **stream)
{
    (void)state;
    (void)desc;
    (void)render;
    (void)lost;
    (void)target;
    return offline_open(stream);
}

static sulfur_status offline_open_capture(void *state, const sulfur_audio_capture_description *desc,
                                          sulfur_audio_capture_fn capture, sulfur_audio_stream_lost_fn lost,
                                          void *target, void **stream)
{
    (void)state;
    (void)desc;
    (void)capture;
    (void)lost;
    (void)target;
    return offline_open(stream);
}

static sulfur_status offline_start_stream(void *stream)
{
    offline_stream *offline = stream;
    atomic_store_explicit(&offline->started, true, memory_order_release);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status offline_stop_stream(void *stream)
{
    offline_stream *offline = stream;
    atomic_store_explicit(&offline->started, false, memory_order_release);
    return SULFUR_STATUS_SUCCESS;
}

static void offline_close_stream(void *stream)
{
    free(stream);
}

static const sulfur_audio_backend offline_backend = {
    .initialize = offline_initialize,
    .shutdown = offline_shutdown,
    .enumerate_devices = offline_enumerate_devices,
    .open_playback = offline_open_playback,
    .open_capture = offline_open_capture,
    .start_stream = offline_start_stream,
    .stop_stream = offline_stop_stream,
    .close_stream = offline_close_stream,
};

const sulfur_audio_backend *sulfur_audio_offline_backend(void)
{
    return &offline_backend;
}

static sulfur_status offline_exchange(sulfur_audio_stream *stream, const sulfur_audio_buffer_view *view,
                                      uint32_t direction)
{
    if (stream == NULL || view == NULL || stream->direction != direction) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (stream->context->backend != &offline_backend) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_status status = sulfur_audio_buffer_view_validate(view);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (!stream_accepts_view(stream, view)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    offline_stream *offline = stream->backend_stream;
    if (offline == NULL || !atomic_load_explicit(&offline->started, memory_order_acquire)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (direction == SULFUR_AUDIO_DEVICE_CAPTURE) {
        stream_capture(stream, view, 0U);
    } else {
        stream_render(stream, view, 0U);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_offline_render(sulfur_audio_stream *stream, const sulfur_audio_buffer_view *destination)
{
    return offline_exchange(stream, destination, SULFUR_AUDIO_DEVICE_PLAYBACK);
}

sulfur_status sulfur_audio_offline_capture(sulfur_audio_stream *stream, const sulfur_audio_buffer_view *source)
{
    return offline_exchange(stream, source, SULFUR_AUDIO_DEVICE_CAPTURE);
}
