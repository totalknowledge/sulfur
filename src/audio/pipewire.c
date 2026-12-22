#define _POSIX_C_SOURCE 200809L

#include "audio_internal.h"

#include <sulfur/audio/pipewire.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#include <pipewire/extensions/metadata.h>
#include <pipewire/pipewire.h>
#include <pipewire/thread-loop.h>
#include <spa/param/audio/format-utils.h>
#include <spa/utils/json.h>
#pragma GCC diagnostic pop

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct pipewire_state {
    struct pw_thread_loop *thread_loop;
    struct pw_loop *loop;
    bool running;
    struct pw_context *context;
    struct pw_core *core;
    struct spa_hook core_listener;
    bool listening;
    int pending;
    bool done;
    int error;
    struct pw_registry *watch_registry;
    struct spa_hook watch_listener;
    struct pw_metadata *watch_metadata;
    struct spa_hook watch_metadata_listener;
    uint32_t *audio_nodes;
    size_t audio_node_count;
    size_t audio_node_capacity;
    sulfur_audio_devices_changed_fn devices_changed;
    void *devices_changed_target;
} pipewire_state;

typedef struct pipewire_node {
    sulfur_audio_device_id serial;
    char *name;
    char *description;
    uint32_t directions;
} pipewire_node;

typedef struct pipewire_discovery {
    struct pw_registry *registry;
    struct spa_hook registry_listener;
    struct pw_metadata *metadata;
    struct spa_hook metadata_listener;
    pipewire_node *nodes;
    size_t count;
    size_t capacity;
    char *default_sink;
    char *default_source;
    sulfur_status status;
} pipewire_discovery;

static void core_done(void *data, uint32_t id, int seq)
{
    pipewire_state *state = data;
    if (id == PW_ID_CORE && seq == state->pending) {
        state->done = true;
        pw_thread_loop_signal(state->thread_loop, false);
    }
}

static void core_error(void *data, uint32_t id, int seq, int res, const char *message)
{
    (void)seq;
    (void)message;
    pipewire_state *state = data;
    if (id == PW_ID_CORE) {
        state->error = res < 0 ? res : -EIO;
        pw_thread_loop_signal(state->thread_loop, false);
    }
}

static const struct pw_core_events core_events = {
    .version = PW_VERSION_CORE_EVENTS,
    .done = core_done,
    .error = core_error,
};

static sulfur_status roundtrip(pipewire_state *state, sulfur_status failure)
{
    if (state->error != 0) {
        return failure;
    }
    state->done = false;
    state->pending = pw_core_sync(state->core, PW_ID_CORE, 0);
    if (state->pending < 0) {
        return failure;
    }
    while (!state->done && state->error == 0) {
        pw_thread_loop_wait(state->thread_loop);
    }
    return state->done ? SULFUR_STATUS_SUCCESS : failure;
}

static void pipewire_release(pipewire_state *state)
{
    if (state->running) {
        pw_thread_loop_stop(state->thread_loop);
    }
    if (state->watch_metadata != NULL) {
        spa_hook_remove(&state->watch_metadata_listener);
        pw_proxy_destroy((struct pw_proxy *)state->watch_metadata);
    }
    if (state->watch_registry != NULL) {
        spa_hook_remove(&state->watch_listener);
        pw_proxy_destroy((struct pw_proxy *)state->watch_registry);
    }
    free(state->audio_nodes);
    if (state->listening) {
        spa_hook_remove(&state->core_listener);
    }
    if (state->core != NULL) {
        pw_core_disconnect(state->core);
    }
    if (state->context != NULL) {
        pw_context_destroy(state->context);
    }
    if (state->thread_loop != NULL) {
        pw_thread_loop_destroy(state->thread_loop);
    }
    pw_deinit();
    free(state);
}

static sulfur_status pipewire_initialize(void *user, void **result)
{
    (void)user;
    pipewire_state *state = calloc(1, sizeof(*state));
    if (state == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    pw_init(NULL, NULL);
    state->thread_loop = pw_thread_loop_new("sulfur-audio", NULL);
    if (state->thread_loop != NULL) {
        state->loop = pw_thread_loop_get_loop(state->thread_loop);
        state->context = pw_context_new(state->loop, NULL, 0);
    }
    if (state->context != NULL) {
        state->core = pw_context_connect(state->context, NULL, 0);
    }
    if (state->core == NULL) {
        pipewire_release(state);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    pw_core_add_listener(state->core, &state->core_listener, &core_events, state);
    state->listening = true;
    if (pw_thread_loop_start(state->thread_loop) < 0) {
        pipewire_release(state);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    state->running = true;
    pw_thread_loop_lock(state->thread_loop);
    sulfur_status status = roundtrip(state, SULFUR_STATUS_INITIALIZATION_FAILED);
    pw_thread_loop_unlock(state->thread_loop);
    if (status != SULFUR_STATUS_SUCCESS) {
        pipewire_release(state);
        return status;
    }
    *result = state;
    return SULFUR_STATUS_SUCCESS;
}

static void pipewire_shutdown(void *state)
{
    pipewire_release(state);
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

static bool media_class_is(const char *media_class, const char *category)
{
    size_t length = strlen(category);
    return strncmp(media_class, category, length) == 0 &&
           (media_class[length] == '\0' || media_class[length] == '/');
}

static uint32_t node_directions(const char *media_class)
{
    if (media_class == NULL) {
        return 0U;
    }
    if (media_class_is(media_class, "Audio/Sink")) {
        return SULFUR_AUDIO_DEVICE_PLAYBACK;
    }
    if (media_class_is(media_class, "Audio/Source")) {
        return SULFUR_AUDIO_DEVICE_CAPTURE;
    }
    if (media_class_is(media_class, "Audio/Duplex")) {
        return SULFUR_AUDIO_DEVICE_PLAYBACK | SULFUR_AUDIO_DEVICE_CAPTURE;
    }
    return 0U;
}

static sulfur_status add_node(pipewire_discovery *discovery, const struct spa_dict *props)
{
    uint32_t directions = node_directions(spa_dict_lookup(props, PW_KEY_MEDIA_CLASS));
    const char *name = spa_dict_lookup(props, PW_KEY_NODE_NAME);
    const char *serial = spa_dict_lookup(props, PW_KEY_OBJECT_SERIAL);
    if (directions == 0U || name == NULL || serial == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    const char *description = spa_dict_lookup(props, PW_KEY_NODE_DESCRIPTION);
    if (description == NULL) {
        description = spa_dict_lookup(props, PW_KEY_NODE_NICK);
    }
    if (discovery->count == discovery->capacity) {
        size_t capacity = discovery->capacity == 0U ? 8U : discovery->capacity * 2U;
        if (capacity > SIZE_MAX / sizeof(*discovery->nodes)) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        pipewire_node *nodes = realloc(discovery->nodes, capacity * sizeof(*nodes));
        if (nodes == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        discovery->nodes = nodes;
        discovery->capacity = capacity;
    }
    pipewire_node node = {
        .serial = strtoull(serial, NULL, 10),
        .name = copy_string(name),
        .description = description != NULL ? copy_string(description) : NULL,
        .directions = directions,
    };
    if (node.name == NULL || (description != NULL && node.description == NULL)) {
        free(node.name);
        free(node.description);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    discovery->nodes[discovery->count++] = node;
    return SULFUR_STATUS_SUCCESS;
}

static int metadata_property(void *data, uint32_t subject, const char *key, const char *type,
                             const char *value)
{
    (void)type;
    pipewire_discovery *discovery = data;
    char **target = NULL;
    if (subject != PW_ID_CORE || key == NULL) {
        return 0;
    }
    if (strcmp(key, "default.audio.sink") == 0) {
        target = &discovery->default_sink;
    } else if (strcmp(key, "default.audio.source") == 0) {
        target = &discovery->default_source;
    } else {
        return 0;
    }
    free(*target);
    *target = NULL;
    if (value == NULL) {
        return 0;
    }
    size_t length = strlen(value);
    char *name = malloc(length + 1U);
    if (name == NULL) {
        discovery->status = SULFUR_STATUS_ALLOCATION_FAILED;
        return 0;
    }
    if (spa_json_str_object_find(value, length, "name", name, length + 1U) <= 0) {
        free(name);
        return 0;
    }
    *target = name;
    return 0;
}

static const struct pw_metadata_events metadata_events = {
    .version = PW_VERSION_METADATA_EVENTS,
    .property = metadata_property,
};

static void registry_global(void *data, uint32_t id, uint32_t permissions, const char *type,
                            uint32_t version, const struct spa_dict *props)
{
    (void)permissions;
    (void)version;
    pipewire_discovery *discovery = data;
    if (discovery->status != SULFUR_STATUS_SUCCESS || props == NULL) {
        return;
    }
    if (strcmp(type, PW_TYPE_INTERFACE_Node) == 0) {
        discovery->status = add_node(discovery, props);
        return;
    }
    const char *metadata_name = spa_dict_lookup(props, PW_KEY_METADATA_NAME);
    if (strcmp(type, PW_TYPE_INTERFACE_Metadata) != 0 || discovery->metadata != NULL ||
        metadata_name == NULL || strcmp(metadata_name, "default") != 0) {
        return;
    }
    discovery->metadata = pw_registry_bind(discovery->registry, id, PW_TYPE_INTERFACE_Metadata,
                                           PW_VERSION_METADATA, 0);
    if (discovery->metadata == NULL) {
        discovery->status = SULFUR_STATUS_ALLOCATION_FAILED;
        return;
    }
    pw_metadata_add_listener(discovery->metadata, &discovery->metadata_listener, &metadata_events,
                             discovery);
}

static const struct pw_registry_events registry_events = {
    .version = PW_VERSION_REGISTRY_EVENTS,
    .global = registry_global,
};

static uint32_t default_directions(const pipewire_discovery *discovery, const pipewire_node *node)
{
    uint32_t directions = 0U;
    if (discovery->default_sink != NULL && strcmp(discovery->default_sink, node->name) == 0) {
        directions |= SULFUR_AUDIO_DEVICE_PLAYBACK;
    }
    if (discovery->default_source != NULL && strcmp(discovery->default_source, node->name) == 0) {
        directions |= SULFUR_AUDIO_DEVICE_CAPTURE;
    }
    return directions & node->directions;
}

static sulfur_status pipewire_enumerate_devices(void *opaque, sulfur_audio_device_report_fn report,
                                                void *target)
{
    pipewire_state *state = opaque;
    pipewire_discovery discovery = {.status = SULFUR_STATUS_SUCCESS};
    pw_thread_loop_lock(state->thread_loop);
    discovery.registry = pw_core_get_registry(state->core, PW_VERSION_REGISTRY, 0);
    if (discovery.registry == NULL) {
        pw_thread_loop_unlock(state->thread_loop);
        return SULFUR_STATUS_ENUMERATION_FAILED;
    }
    pw_registry_add_listener(discovery.registry, &discovery.registry_listener, &registry_events, &discovery);
    sulfur_status status = roundtrip(state, SULFUR_STATUS_ENUMERATION_FAILED);
    if (status == SULFUR_STATUS_SUCCESS && discovery.metadata != NULL) {
        status = roundtrip(state, SULFUR_STATUS_ENUMERATION_FAILED);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = discovery.status;
    }
    for (size_t index = 0U; status == SULFUR_STATUS_SUCCESS && index < discovery.count; index++) {
        const pipewire_node *node = &discovery.nodes[index];
        const sulfur_audio_device_information info = {
            .id = node->serial,
            .name = node->name,
            .description = node->description,
            .directions = node->directions,
            .default_directions = default_directions(&discovery, node),
        };
        status = report(target, &info);
    }

    if (discovery.metadata != NULL) {
        spa_hook_remove(&discovery.metadata_listener);
        pw_proxy_destroy((struct pw_proxy *)discovery.metadata);
    }
    spa_hook_remove(&discovery.registry_listener);
    pw_proxy_destroy((struct pw_proxy *)discovery.registry);
    pw_thread_loop_unlock(state->thread_loop);
    for (size_t index = 0U; index < discovery.count; index++) {
        free(discovery.nodes[index].name);
        free(discovery.nodes[index].description);
    }
    free(discovery.nodes);
    free(discovery.default_sink);
    free(discovery.default_source);
    return status;
}

static void announce_devices_changed(pipewire_state *state)
{
    state->devices_changed(state->devices_changed_target);
}

static bool default_device_key(const char *key)
{
    return key == NULL || strcmp(key, "default.audio.sink") == 0 || strcmp(key, "default.audio.source") == 0;
}

static int watch_metadata_property(void *data, uint32_t subject, const char *key, const char *type,
                                   const char *value)
{
    (void)type;
    (void)value;
    if (subject == PW_ID_CORE && default_device_key(key)) {
        announce_devices_changed(data);
    }
    return 0;
}

static const struct pw_metadata_events watch_metadata_events = {
    .version = PW_VERSION_METADATA_EVENTS,
    .property = watch_metadata_property,
};

static void remember_audio_node(pipewire_state *state, uint32_t id)
{
    if (state->audio_node_count == state->audio_node_capacity) {
        size_t capacity = state->audio_node_capacity == 0U ? 16U : state->audio_node_capacity * 2U;
        uint32_t *nodes = capacity <= SIZE_MAX / sizeof(*nodes) ? realloc(state->audio_nodes, capacity * sizeof(*nodes))
                                                                : NULL;
        if (nodes == NULL) {
            return;
        }
        state->audio_nodes = nodes;
        state->audio_node_capacity = capacity;
    }
    state->audio_nodes[state->audio_node_count++] = id;
}

static void watch_global(void *data, uint32_t id, uint32_t permissions, const char *type, uint32_t version,
                         const struct spa_dict *props)
{
    (void)permissions;
    (void)version;
    pipewire_state *state = data;
    if (props == NULL) {
        return;
    }
    if (strcmp(type, PW_TYPE_INTERFACE_Node) == 0) {
        if (node_directions(spa_dict_lookup(props, PW_KEY_MEDIA_CLASS)) != 0U) {
            remember_audio_node(state, id);
            announce_devices_changed(state);
        }
        return;
    }
    const char *metadata_name = spa_dict_lookup(props, PW_KEY_METADATA_NAME);
    if (strcmp(type, PW_TYPE_INTERFACE_Metadata) != 0 || state->watch_metadata != NULL || metadata_name == NULL ||
        strcmp(metadata_name, "default") != 0) {
        return;
    }
    state->watch_metadata = pw_registry_bind(state->watch_registry, id, PW_TYPE_INTERFACE_Metadata,
                                             PW_VERSION_METADATA, 0);
    if (state->watch_metadata != NULL) {
        pw_metadata_add_listener(state->watch_metadata, &state->watch_metadata_listener, &watch_metadata_events,
                                 state);
    }
}

static void watch_global_remove(void *data, uint32_t id)
{
    pipewire_state *state = data;
    for (size_t index = 0U; index < state->audio_node_count; index++) {
        if (state->audio_nodes[index] == id) {
            state->audio_nodes[index] = state->audio_nodes[--state->audio_node_count];
            announce_devices_changed(state);
            return;
        }
    }
}

static const struct pw_registry_events watch_events = {
    .version = PW_VERSION_REGISTRY_EVENTS,
    .global = watch_global,
    .global_remove = watch_global_remove,
};

static sulfur_status pipewire_watch_devices(void *opaque, sulfur_audio_devices_changed_fn changed, void *target)
{
    pipewire_state *state = opaque;
    pw_thread_loop_lock(state->thread_loop);
    state->devices_changed = changed;
    state->devices_changed_target = target;
    state->watch_registry = pw_core_get_registry(state->core, PW_VERSION_REGISTRY, 0);
    if (state->watch_registry != NULL) {
        pw_registry_add_listener(state->watch_registry, &state->watch_listener, &watch_events, state);
    }
    pw_thread_loop_unlock(state->thread_loop);
    return state->watch_registry != NULL ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INITIALIZATION_FAILED;
}

typedef struct pipewire_stream {
    pipewire_state *state;
    struct pw_stream *stream;
    struct spa_hook listener;
    sulfur_audio_format format;
    size_t stride;
    uint32_t planes;
    sulfur_audio_render_fn render;
    sulfur_audio_capture_fn capture;
    sulfur_audio_stream_lost_fn lost;
    void *target;
    enum pw_stream_state stream_state;
    bool connected;
} pipewire_stream;

static enum spa_audio_format spa_sample_format(const sulfur_audio_format *format)
{
    static const enum spa_audio_format interleaved[] = {
        [SULFUR_AUDIO_SAMPLE_U8] = SPA_AUDIO_FORMAT_U8,         [SULFUR_AUDIO_SAMPLE_S16] = SPA_AUDIO_FORMAT_S16,
        [SULFUR_AUDIO_SAMPLE_S24] = SPA_AUDIO_FORMAT_S24,       [SULFUR_AUDIO_SAMPLE_S24_32] = SPA_AUDIO_FORMAT_S24_32,
        [SULFUR_AUDIO_SAMPLE_S32] = SPA_AUDIO_FORMAT_S32,       [SULFUR_AUDIO_SAMPLE_F32] = SPA_AUDIO_FORMAT_F32,
        [SULFUR_AUDIO_SAMPLE_F64] = SPA_AUDIO_FORMAT_F64,
    };
    static const enum spa_audio_format planar[] = {
        [SULFUR_AUDIO_SAMPLE_U8] = SPA_AUDIO_FORMAT_U8P,        [SULFUR_AUDIO_SAMPLE_S16] = SPA_AUDIO_FORMAT_S16P,
        [SULFUR_AUDIO_SAMPLE_S24] = SPA_AUDIO_FORMAT_S24P,      [SULFUR_AUDIO_SAMPLE_S24_32] = SPA_AUDIO_FORMAT_S24_32P,
        [SULFUR_AUDIO_SAMPLE_S32] = SPA_AUDIO_FORMAT_S32P,      [SULFUR_AUDIO_SAMPLE_F32] = SPA_AUDIO_FORMAT_F32P,
        [SULFUR_AUDIO_SAMPLE_F64] = SPA_AUDIO_FORMAT_F64P,
    };
    return format->layout == SULFUR_AUDIO_PLANAR ? planar[format->sample_type] : interleaved[format->sample_type];
}

static uint32_t spa_channel(sulfur_audio_channel channel, uint32_t *auxiliary)
{
    static const uint32_t positions[] = {
        [SULFUR_AUDIO_CHANNEL_FRONT_LEFT] = SPA_AUDIO_CHANNEL_FL,
        [SULFUR_AUDIO_CHANNEL_FRONT_RIGHT] = SPA_AUDIO_CHANNEL_FR,
        [SULFUR_AUDIO_CHANNEL_FRONT_CENTER] = SPA_AUDIO_CHANNEL_FC,
        [SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY] = SPA_AUDIO_CHANNEL_LFE,
        [SULFUR_AUDIO_CHANNEL_BACK_LEFT] = SPA_AUDIO_CHANNEL_RL,
        [SULFUR_AUDIO_CHANNEL_BACK_RIGHT] = SPA_AUDIO_CHANNEL_RR,
        [SULFUR_AUDIO_CHANNEL_FRONT_LEFT_OF_CENTER] = SPA_AUDIO_CHANNEL_FLC,
        [SULFUR_AUDIO_CHANNEL_FRONT_RIGHT_OF_CENTER] = SPA_AUDIO_CHANNEL_FRC,
        [SULFUR_AUDIO_CHANNEL_BACK_CENTER] = SPA_AUDIO_CHANNEL_RC,
        [SULFUR_AUDIO_CHANNEL_SIDE_LEFT] = SPA_AUDIO_CHANNEL_SL,
        [SULFUR_AUDIO_CHANNEL_SIDE_RIGHT] = SPA_AUDIO_CHANNEL_SR,
        [SULFUR_AUDIO_CHANNEL_TOP_CENTER] = SPA_AUDIO_CHANNEL_TC,
        [SULFUR_AUDIO_CHANNEL_TOP_FRONT_LEFT] = SPA_AUDIO_CHANNEL_TFL,
        [SULFUR_AUDIO_CHANNEL_TOP_FRONT_CENTER] = SPA_AUDIO_CHANNEL_TFC,
        [SULFUR_AUDIO_CHANNEL_TOP_FRONT_RIGHT] = SPA_AUDIO_CHANNEL_TFR,
        [SULFUR_AUDIO_CHANNEL_TOP_BACK_LEFT] = SPA_AUDIO_CHANNEL_TRL,
        [SULFUR_AUDIO_CHANNEL_TOP_BACK_CENTER] = SPA_AUDIO_CHANNEL_TRC,
        [SULFUR_AUDIO_CHANNEL_TOP_BACK_RIGHT] = SPA_AUDIO_CHANNEL_TRR,
        [SULFUR_AUDIO_CHANNEL_FRONT_LEFT_WIDE] = SPA_AUDIO_CHANNEL_FLW,
        [SULFUR_AUDIO_CHANNEL_FRONT_RIGHT_WIDE] = SPA_AUDIO_CHANNEL_FRW,
        [SULFUR_AUDIO_CHANNEL_TOP_SIDE_LEFT] = SPA_AUDIO_CHANNEL_TSL,
        [SULFUR_AUDIO_CHANNEL_TOP_SIDE_RIGHT] = SPA_AUDIO_CHANNEL_TSR,
        [SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY_2] = SPA_AUDIO_CHANNEL_LFE2,
        [SULFUR_AUDIO_CHANNEL_BOTTOM_FRONT_CENTER] = SPA_AUDIO_CHANNEL_BC,
        [SULFUR_AUDIO_CHANNEL_BOTTOM_FRONT_LEFT] = SPA_AUDIO_CHANNEL_BLC,
        [SULFUR_AUDIO_CHANNEL_BOTTOM_FRONT_RIGHT] = SPA_AUDIO_CHANNEL_BRC,
    };
    if (channel == SULFUR_AUDIO_CHANNEL_UNPOSITIONED || channel == SULFUR_AUDIO_CHANNEL_BOTTOM_BACK_LEFT ||
        channel == SULFUR_AUDIO_CHANNEL_BOTTOM_BACK_RIGHT) {
        return SPA_AUDIO_CHANNEL_AUX0 + (*auxiliary)++;
    }
    return positions[channel];
}

static void stream_state_changed(void *data, enum pw_stream_state old, enum pw_stream_state state,
                                 const char *error)
{
    (void)error;
    pipewire_stream *stream = data;
    stream->stream_state = state;
    if (stream->connected && (state == PW_STREAM_STATE_ERROR ||
                              (state == PW_STREAM_STATE_UNCONNECTED && old != PW_STREAM_STATE_UNCONNECTED))) {
        stream->lost(stream->target);
    }
    pw_thread_loop_signal(stream->state->thread_loop, false);
}

static bool stream_delays(const pipewire_stream *stream, int64_t *now, int64_t *delay_ns)
{
    struct pw_time time;
    if (pw_stream_get_time_n(stream->stream, &time, sizeof(time)) < 0 || time.now <= 0 || time.rate.denom == 0U) {
        return false;
    }
    int64_t graph_ns = time.delay * (int64_t)SPA_NSEC_PER_SEC * (int64_t)time.rate.num / (int64_t)time.rate.denom;
    int64_t buffered_ns = (int64_t)(time.buffered * SPA_NSEC_PER_SEC / stream->format.sample_rate);
    *now = time.now;
    *delay_ns = graph_ns + buffered_ns;
    return true;
}

static uint64_t presentation_time(const pipewire_stream *stream)
{
    int64_t now = 0;
    int64_t delay_ns = 0;
    if (!stream_delays(stream, &now, &delay_ns)) {
        return 0U;
    }
    int64_t presentation = now + delay_ns;
    return presentation > 0 ? (uint64_t)presentation : 0U;
}

static uint64_t capture_time(const pipewire_stream *stream, size_t frames)
{
    int64_t now = 0;
    int64_t delay_ns = 0;
    if (!stream_delays(stream, &now, &delay_ns)) {
        return 0U;
    }
    int64_t captured = now - delay_ns - (int64_t)(frames * SPA_NSEC_PER_SEC / stream->format.sample_rate);
    return captured > 0 ? (uint64_t)captured : 0U;
}

static bool map_planes(const pipewire_stream *stream, struct spa_buffer *spa, bool filled,
                       sulfur_audio_buffer_view *view)
{
    *view = (sulfur_audio_buffer_view){.format = stream->format, .frames = SIZE_MAX};
    if (spa->n_datas < stream->planes) {
        view->frames = 0U;
        return false;
    }
    for (uint32_t plane = 0U; plane < stream->planes; plane++) {
        struct spa_data *data_plane = &spa->datas[plane];
        if (data_plane->data == NULL) {
            view->frames = 0U;
            return false;
        }
        size_t offset = 0U;
        size_t bytes = data_plane->maxsize;
        if (filled) {
            offset = data_plane->chunk->offset % data_plane->maxsize;
            bytes = data_plane->chunk->size;
            if (bytes > data_plane->maxsize - offset) {
                bytes = data_plane->maxsize - offset;
            }
        }
        view->planes[plane] = (uint8_t *)data_plane->data + offset;
        size_t frames = bytes / stream->stride;
        if (frames < view->frames) {
            view->frames = frames;
        }
    }
    return true;
}

static void playback_process(void *data)
{
    pipewire_stream *playback = data;
    struct pw_buffer *buffer = pw_stream_dequeue_buffer(playback->stream);
    if (buffer == NULL) {
        return;
    }
    sulfur_audio_buffer_view view;
    bool mapped = map_planes(playback, buffer->buffer, false, &view);
    if (buffer->requested != 0U && buffer->requested < view.frames) {
        view.frames = (size_t)buffer->requested;
    }
    if (view.frames > 0U) {
        playback->render(playback->target, &view, presentation_time(playback));
    }
    for (uint32_t plane = 0U; mapped && plane < playback->planes; plane++) {
        struct spa_chunk *chunk = buffer->buffer->datas[plane].chunk;
        chunk->offset = 0U;
        chunk->stride = (int32_t)playback->stride;
        chunk->size = (uint32_t)(view.frames * playback->stride);
    }
    pw_stream_queue_buffer(playback->stream, buffer);
}

static void capture_process(void *data)
{
    pipewire_stream *capture = data;
    struct pw_buffer *buffer = pw_stream_dequeue_buffer(capture->stream);
    if (buffer == NULL) {
        return;
    }
    sulfur_audio_buffer_view view;
    map_planes(capture, buffer->buffer, true, &view);
    if (view.frames > 0U) {
        capture->capture(capture->target, &view, capture_time(capture, view.frames));
    }
    pw_stream_queue_buffer(capture->stream, buffer);
}

static const struct pw_stream_events playback_events = {
    .version = PW_VERSION_STREAM_EVENTS,
    .state_changed = stream_state_changed,
    .process = playback_process,
};

static const struct pw_stream_events capture_events = {
    .version = PW_VERSION_STREAM_EVENTS,
    .state_changed = stream_state_changed,
    .process = capture_process,
};

static void stream_release(pipewire_stream *stream)
{
    if (stream->stream != NULL) {
        spa_hook_remove(&stream->listener);
        pw_stream_destroy(stream->stream);
    }
    free(stream);
}

static sulfur_status open_stream(pipewire_state *state, sulfur_audio_device_id device, const sulfur_audio_format *format,
                                 bool capture, pipewire_stream *stream)
{
    size_t sample_size = 0U;
    sulfur_status status = sulfur_audio_sample_size(format->sample_type, &sample_size);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(stream);
        return status;
    }
    stream->state = state;
    stream->format = *format;
    stream->planes = format->layout == SULFUR_AUDIO_PLANAR ? format->channel_count : 1U;
    stream->stride = format->layout == SULFUR_AUDIO_PLANAR ? sample_size : sample_size * format->channel_count;
    stream->stream_state = PW_STREAM_STATE_UNCONNECTED;

    struct spa_audio_info_raw info = {
        .format = spa_sample_format(format),
        .rate = format->sample_rate,
        .channels = format->channel_count,
    };
    uint32_t auxiliary = 0U;
    for (uint32_t channel = 0U; channel < format->channel_count; channel++) {
        info.position[channel] = spa_channel(format->channels[channel], &auxiliary);
    }
    uint8_t pod[1024];
    struct spa_pod_builder builder = SPA_POD_BUILDER_INIT(pod, sizeof(pod));
    const struct spa_pod *params[] = {spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &info)};

    pw_thread_loop_lock(state->thread_loop);
    struct pw_properties *props = pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY,
                                                    capture ? "Capture" : "Playback", NULL);
    if (props != NULL && device != SULFUR_AUDIO_DEFAULT_DEVICE) {
        pw_properties_setf(props, PW_KEY_TARGET_OBJECT, "%" PRIu64, device);
        pw_properties_set(props, PW_KEY_NODE_DONT_RECONNECT, "true");
    }
    if (props != NULL) {
        stream->stream = pw_stream_new(state->core, capture ? "Sulfur capture" : "Sulfur playback", props);
    }
    if (params[0] == NULL || stream->stream == NULL) {
        status = props == NULL || params[0] == NULL ? SULFUR_STATUS_ALLOCATION_FAILED
                                                    : SULFUR_STATUS_INITIALIZATION_FAILED;
    } else {
        pw_stream_add_listener(stream->stream, &stream->listener, capture ? &capture_events : &playback_events,
                               stream);
        enum pw_stream_flags flags = PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS |
                                     PW_STREAM_FLAG_RT_PROCESS | PW_STREAM_FLAG_INACTIVE;
        if (pw_stream_connect(stream->stream, capture ? PW_DIRECTION_INPUT : PW_DIRECTION_OUTPUT, PW_ID_ANY, flags,
                              params, 1U) < 0) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        while (status == SULFUR_STATUS_SUCCESS && state->error == 0 &&
               stream->stream_state != PW_STREAM_STATE_PAUSED && stream->stream_state != PW_STREAM_STATE_STREAMING &&
               stream->stream_state != PW_STREAM_STATE_ERROR) {
            pw_thread_loop_wait(state->thread_loop);
        }
        if (status == SULFUR_STATUS_SUCCESS &&
            (state->error != 0 || stream->stream_state == PW_STREAM_STATE_ERROR)) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        stream_release(stream);
    } else {
        stream->connected = true;
    }
    pw_thread_loop_unlock(state->thread_loop);
    return status;
}

static sulfur_status pipewire_open_playback(void *opaque, const sulfur_audio_playback_description *desc,
                                            sulfur_audio_render_fn render, sulfur_audio_stream_lost_fn lost,
                                            void *target, void **result)
{
    pipewire_stream *playback = calloc(1, sizeof(*playback));
    if (playback == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    playback->render = render;
    playback->lost = lost;
    playback->target = target;
    sulfur_status status = open_stream(opaque, desc->device, &desc->format, false, playback);
    if (status == SULFUR_STATUS_SUCCESS) {
        *result = playback;
    }
    return status;
}

static sulfur_status pipewire_open_capture(void *opaque, const sulfur_audio_capture_description *desc,
                                           sulfur_audio_capture_fn capture, sulfur_audio_stream_lost_fn lost,
                                           void *target, void **result)
{
    pipewire_stream *recording = calloc(1, sizeof(*recording));
    if (recording == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    recording->capture = capture;
    recording->lost = lost;
    recording->target = target;
    sulfur_status status = open_stream(opaque, desc->device, &desc->format, true, recording);
    if (status == SULFUR_STATUS_SUCCESS) {
        *result = recording;
    }
    return status;
}

static sulfur_status stream_set_active(void *opaque, bool active)
{
    pipewire_stream *stream = opaque;
    pw_thread_loop_lock(stream->state->thread_loop);
    int result = pw_stream_set_active(stream->stream, active);
    pw_thread_loop_unlock(stream->state->thread_loop);
    return result < 0 ? SULFUR_STATUS_INITIALIZATION_FAILED : SULFUR_STATUS_SUCCESS;
}

static sulfur_status pipewire_start_stream(void *stream)
{
    return stream_set_active(stream, true);
}

static sulfur_status pipewire_stop_stream(void *stream)
{
    return stream_set_active(stream, false);
}

static void pipewire_close_stream(void *stream)
{
    pipewire_stream *opened = stream;
    struct pw_thread_loop *thread_loop = opened->state->thread_loop;
    pw_thread_loop_lock(thread_loop);
    stream_release(opened);
    pw_thread_loop_unlock(thread_loop);
}

static const sulfur_audio_backend pipewire_backend = {
    .initialize = pipewire_initialize,
    .shutdown = pipewire_shutdown,
    .enumerate_devices = pipewire_enumerate_devices,
    .watch_devices = pipewire_watch_devices,
    .open_playback = pipewire_open_playback,
    .open_capture = pipewire_open_capture,
    .start_stream = pipewire_start_stream,
    .stop_stream = pipewire_stop_stream,
    .close_stream = pipewire_close_stream,
};

const sulfur_audio_backend *sulfur_audio_pipewire_backend(void)
{
    return &pipewire_backend;
}
