#include <audio/audio_internal.h>

#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <cmocka.h>

typedef struct test_backend_probe {
    sulfur_status connect_result;
    const sulfur_audio_device_information *devices;
    size_t device_count;
    sulfur_status enumerate_result;
    unsigned enumerate_calls;
    unsigned initialize_calls;
    unsigned shutdown_calls;
    unsigned live_allocations;
    void *last_state;
    sulfur_status open_result;
    sulfur_audio_playback_description opened;
    sulfur_audio_render_fn render;
    void *render_target;
    sulfur_audio_stream_lost_fn lost;
    sulfur_audio_capture_description captured;
    sulfur_audio_capture_fn capture;
    void *capture_target;
    unsigned open_calls;
    unsigned close_calls;
    unsigned start_calls;
    unsigned stop_calls;
    sulfur_status watch_result;
    sulfur_audio_devices_changed_fn devices_changed;
    void *devices_changed_target;
} test_backend_probe;

typedef struct test_backend_state {
    test_backend_probe *probe;
    void *connection;
} test_backend_state;

static sulfur_status test_backend_initialize(void *user, void **state)
{
    test_backend_probe *probe = user;
    probe->initialize_calls++;
    test_backend_state *backend_state = malloc(sizeof(*backend_state));
    if (backend_state == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    probe->live_allocations++;
    backend_state->probe = probe;
    backend_state->connection = malloc(1);
    if (backend_state->connection == NULL) {
        free(backend_state);
        probe->live_allocations--;
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    probe->live_allocations++;
    if (probe->connect_result != SULFUR_STATUS_SUCCESS) {
        free(backend_state->connection);
        free(backend_state);
        probe->live_allocations -= 2U;
        return probe->connect_result;
    }
    probe->last_state = backend_state;
    *state = backend_state;
    return SULFUR_STATUS_SUCCESS;
}

static void test_backend_shutdown(void *state)
{
    test_backend_state *backend_state = state;
    test_backend_probe *probe = backend_state->probe;
    assert_ptr_equal(state, probe->last_state);
    probe->shutdown_calls++;
    free(backend_state->connection);
    free(backend_state);
    probe->live_allocations -= 2U;
}

static sulfur_status test_backend_enumerate(void *state, sulfur_audio_device_report_fn report, void *target)
{
    test_backend_state *backend_state = state;
    test_backend_probe *probe = backend_state->probe;
    probe->enumerate_calls++;
    for (size_t index = 0U; index < probe->device_count; index++) {
        sulfur_status status = report(target, &probe->devices[index]);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return probe->enumerate_result;
}

static sulfur_status test_backend_watch_devices(void *state, sulfur_audio_devices_changed_fn changed, void *target)
{
    test_backend_state *backend_state = state;
    test_backend_probe *probe = backend_state->probe;
    if (probe->watch_result != SULFUR_STATUS_SUCCESS) {
        return probe->watch_result;
    }
    probe->devices_changed = changed;
    probe->devices_changed_target = target;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status test_backend_open_playback(void *state, const sulfur_audio_playback_description *desc,
                                                sulfur_audio_render_fn render, sulfur_audio_stream_lost_fn lost,
                                                void *target, void **stream)
{
    test_backend_state *backend_state = state;
    test_backend_probe *probe = backend_state->probe;
    probe->open_calls++;
    if (probe->open_result != SULFUR_STATUS_SUCCESS) {
        return probe->open_result;
    }
    probe->opened = *desc;
    probe->render = render;
    probe->lost = lost;
    probe->render_target = target;
    *stream = probe;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status test_backend_open_capture(void *state, const sulfur_audio_capture_description *desc,
                                               sulfur_audio_capture_fn capture, sulfur_audio_stream_lost_fn lost,
                                               void *target, void **stream)
{
    test_backend_state *backend_state = state;
    test_backend_probe *probe = backend_state->probe;
    probe->open_calls++;
    if (probe->open_result != SULFUR_STATUS_SUCCESS) {
        return probe->open_result;
    }
    probe->captured = *desc;
    probe->capture = capture;
    probe->lost = lost;
    probe->capture_target = target;
    *stream = probe;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status test_backend_start_stream(void *stream)
{
    test_backend_probe *probe = stream;
    probe->start_calls++;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status test_backend_stop_stream(void *stream)
{
    test_backend_probe *probe = stream;
    probe->stop_calls++;
    return SULFUR_STATUS_SUCCESS;
}

static void test_backend_close_stream(void *stream)
{
    test_backend_probe *probe = stream;
    probe->close_calls++;
    probe->render = NULL;
    probe->capture = NULL;
}

static sulfur_audio_backend test_backend(test_backend_probe *probe)
{
    return (sulfur_audio_backend){
        .initialize = test_backend_initialize,
        .shutdown = test_backend_shutdown,
        .enumerate_devices = test_backend_enumerate,
        .watch_devices = test_backend_watch_devices,
        .open_playback = test_backend_open_playback,
        .open_capture = test_backend_open_capture,
        .start_stream = test_backend_start_stream,
        .stop_stream = test_backend_stop_stream,
        .close_stream = test_backend_close_stream,
        .user = probe,
    };
}

#ifdef __linux__
static bool failing_calloc;
static bool failing_allocation;
static unsigned remaining_allocations;

static bool fail_allocation(void)
{
    if (failing_allocation && remaining_allocations-- == 0U) {
        failing_allocation = false;
        return true;
    }
    return false;
}

void *__real_calloc(size_t count, size_t size);
void *__wrap_calloc(size_t count, size_t size)
{
    if (failing_calloc) {
        failing_calloc = false;
        return NULL;
    }
    return __real_calloc(count, size);
}

void *__real_malloc(size_t size);
void *__wrap_malloc(size_t size)
{
    return fail_allocation() ? NULL : __real_malloc(size);
}

void *__real_realloc(void *pointer, size_t size);
void *__wrap_realloc(void *pointer, size_t size)
{
    return fail_allocation() ? NULL : __real_realloc(pointer, size);
}
#endif

static const sulfur_audio_device_information test_devices[] = {
    {.id = 41U, .name = "speakers", .description = "Built-in Speakers",
     .directions = SULFUR_AUDIO_DEVICE_PLAYBACK, .default_directions = SULFUR_AUDIO_DEVICE_PLAYBACK},
    {.id = 42U, .name = "microphone", .description = NULL, .directions = SULFUR_AUDIO_DEVICE_CAPTURE},
    {.id = 7U, .name = "headset", .description = "Headset",
     .directions = SULFUR_AUDIO_DEVICE_PLAYBACK | SULFUR_AUDIO_DEVICE_CAPTURE,
     .default_directions = SULFUR_AUDIO_DEVICE_CAPTURE},
};

static void test_context_create_destroy(void **state)
{
    (void)state;
    sulfur_audio_context *context = NULL;
    assert_int_equal(sulfur_audio_context_create(&context), SULFUR_STATUS_SUCCESS);
    assert_non_null(context);
    assert_null(sulfur_audio_context_backend(context));
    sulfur_audio_context_destroy(context);
    sulfur_audio_context_destroy(NULL);

    for (unsigned iteration = 0U; iteration < 8U; iteration++) {
        assert_int_equal(sulfur_audio_context_create(&context), SULFUR_STATUS_SUCCESS);
        sulfur_audio_context_destroy(context);
    }
}

static void test_invalid_arguments(void **state)
{
    (void)state;
    test_backend_probe probe = {.connect_result = SULFUR_STATUS_SUCCESS};
    sulfur_audio_backend backend = test_backend(&probe);
    sulfur_audio_backend missing_initialize = backend;
    missing_initialize.initialize = NULL;
    sulfur_audio_backend missing_shutdown = backend;
    missing_shutdown.shutdown = NULL;
    sulfur_audio_backend missing_enumerate = backend;
    missing_enumerate.enumerate_devices = NULL;

    assert_int_equal(sulfur_audio_context_create(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_backend_initialize(NULL, &backend), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_backend_shutdown(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(sulfur_audio_context_backend(NULL));

    sulfur_audio_context *context = NULL;
    assert_int_equal(sulfur_audio_context_create(&context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_backend_initialize(context, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_backend_initialize(context, &missing_initialize), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_backend_initialize(context, &missing_shutdown), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_backend_initialize(context, &missing_enumerate), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_device_information info;
    size_t count = 0U;
    assert_int_equal(sulfur_audio_device_refresh(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_device_count(NULL, &count), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_device_count(context, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_device_at(NULL, 0U, &info), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_device_at(context, 0U, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_device_get(NULL, 41U, &info), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_device_get(context, 41U, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(probe.initialize_calls, 0U);
    assert_null(sulfur_audio_context_backend(context));
    sulfur_audio_context_destroy(context);
}

static void test_backend_lifecycle(void **state)
{
    (void)state;
    test_backend_probe probe = {.connect_result = SULFUR_STATUS_SUCCESS};
    sulfur_audio_backend backend = test_backend(&probe);
    sulfur_audio_context *context = NULL;
    assert_int_equal(sulfur_audio_context_create(&context), SULFUR_STATUS_SUCCESS);

    assert_int_equal(sulfur_audio_backend_initialize(context, &backend), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(sulfur_audio_context_backend(context), &backend);
    assert_int_equal(probe.initialize_calls, 1U);
    assert_int_equal(probe.live_allocations, 2U);

    assert_int_equal(sulfur_audio_backend_initialize(context, &backend), SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(probe.initialize_calls, 1U);
    assert_int_equal(probe.live_allocations, 2U);

    assert_int_equal(sulfur_audio_backend_shutdown(context), SULFUR_STATUS_SUCCESS);
    assert_null(sulfur_audio_context_backend(context));
    assert_int_equal(probe.shutdown_calls, 1U);
    assert_int_equal(probe.live_allocations, 0U);

    assert_int_equal(sulfur_audio_backend_initialize(context, &backend), SULFUR_STATUS_SUCCESS);
    assert_int_equal(probe.initialize_calls, 2U);
    assert_int_equal(sulfur_audio_backend_shutdown(context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(probe.shutdown_calls, 2U);
    assert_int_equal(probe.live_allocations, 0U);
    sulfur_audio_context_destroy(context);
    assert_int_equal(probe.shutdown_calls, 2U);
}

static void test_backend_initialization_failure(void **state)
{
    (void)state;
    test_backend_probe probe = {.connect_result = SULFUR_STATUS_UNSUPPORTED};
    sulfur_audio_backend backend = test_backend(&probe);
    sulfur_audio_context *context = NULL;
    assert_int_equal(sulfur_audio_context_create(&context), SULFUR_STATUS_SUCCESS);

    assert_int_equal(sulfur_audio_backend_initialize(context, &backend), SULFUR_STATUS_UNSUPPORTED);
    assert_null(sulfur_audio_context_backend(context));
    assert_int_equal(probe.initialize_calls, 1U);
    assert_int_equal(probe.shutdown_calls, 0U);
    assert_int_equal(probe.live_allocations, 0U);

    probe.connect_result = SULFUR_STATUS_SUCCESS;
    assert_int_equal(sulfur_audio_backend_initialize(context, &backend), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(sulfur_audio_context_backend(context), &backend);
    sulfur_audio_context_destroy(context);
    assert_int_equal(probe.shutdown_calls, 1U);
    assert_int_equal(probe.live_allocations, 0U);
}

static void test_partial_initialization_cleanup(void **state)
{
    (void)state;
    test_backend_probe probe = {.connect_result = SULFUR_STATUS_ALLOCATION_FAILED};
    sulfur_audio_backend backend = test_backend(&probe);
    sulfur_audio_context *context = NULL;
    assert_int_equal(sulfur_audio_context_create(&context), SULFUR_STATUS_SUCCESS);

    assert_int_equal(sulfur_audio_backend_initialize(context, &backend), SULFUR_STATUS_ALLOCATION_FAILED);
    assert_int_equal(probe.live_allocations, 0U);
    assert_null(sulfur_audio_context_backend(context));
    assert_int_equal(sulfur_audio_backend_shutdown(context), SULFUR_STATUS_SUCCESS);
    sulfur_audio_context_destroy(context);
    assert_int_equal(probe.shutdown_calls, 0U);
}

static void test_destruction_releases_backend(void **state)
{
    (void)state;
    test_backend_probe probe = {.connect_result = SULFUR_STATUS_SUCCESS};
    sulfur_audio_backend backend = test_backend(&probe);
    sulfur_audio_context *context = NULL;
    assert_int_equal(sulfur_audio_context_create(&context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_backend_initialize(context, &backend), SULFUR_STATUS_SUCCESS);

    sulfur_audio_context_destroy(context);
    assert_int_equal(probe.shutdown_calls, 1U);
    assert_int_equal(probe.live_allocations, 0U);
    assert_ptr_equal(backend.user, &probe);
    assert_ptr_equal(backend.initialize, test_backend_initialize);
}

static void test_context_without_backend(void **state)
{
    (void)state;
    sulfur_audio_context *context = NULL;
    assert_int_equal(sulfur_audio_context_create(&context), SULFUR_STATUS_SUCCESS);
    assert_null(sulfur_audio_context_backend(context));
    assert_int_equal(sulfur_audio_backend_shutdown(context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_backend_shutdown(context), SULFUR_STATUS_SUCCESS);
    assert_null(sulfur_audio_context_backend(context));
    size_t count = 1U;
    assert_int_equal(sulfur_audio_device_refresh(context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_device_count(context, &count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 0U);
    sulfur_audio_device_information info;
    assert_int_equal(sulfur_audio_device_at(context, 0U, &info), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_audio_device_get(context, 41U, &info), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_context_destroy(context);
}

static void test_independent_contexts(void **state)
{
    (void)state;
    test_backend_probe first_probe = {.connect_result = SULFUR_STATUS_SUCCESS};
    test_backend_probe second_probe = {.connect_result = SULFUR_STATUS_SUCCESS};
    sulfur_audio_backend first_backend = test_backend(&first_probe);
    sulfur_audio_backend second_backend = test_backend(&second_probe);
    sulfur_audio_context *first = NULL;
    sulfur_audio_context *second = NULL;
    sulfur_audio_context *third = NULL;
    assert_int_equal(sulfur_audio_context_create(&first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_context_create(&second), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_context_create(&third), SULFUR_STATUS_SUCCESS);
    assert_ptr_not_equal(first, second);

    assert_int_equal(sulfur_audio_backend_initialize(first, &first_backend), SULFUR_STATUS_SUCCESS);
    assert_null(sulfur_audio_context_backend(second));
    assert_null(sulfur_audio_context_backend(third));

    assert_int_equal(sulfur_audio_backend_initialize(second, &second_backend), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(sulfur_audio_context_backend(first), &first_backend);
    assert_ptr_equal(sulfur_audio_context_backend(second), &second_backend);

    second_probe.connect_result = SULFUR_STATUS_UNSUPPORTED;
    assert_int_equal(sulfur_audio_backend_initialize(third, &second_backend), SULFUR_STATUS_UNSUPPORTED);
    assert_ptr_equal(sulfur_audio_context_backend(second), &second_backend);
    assert_int_equal(second_probe.live_allocations, 2U);

    assert_int_equal(sulfur_audio_backend_shutdown(first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(first_probe.shutdown_calls, 1U);
    assert_int_equal(second_probe.shutdown_calls, 0U);
    assert_ptr_equal(sulfur_audio_context_backend(second), &second_backend);

    sulfur_audio_context_destroy(second);
    assert_int_equal(second_probe.shutdown_calls, 1U);
    assert_int_equal(first_probe.live_allocations, 0U);
    assert_int_equal(second_probe.live_allocations, 0U);
    sulfur_audio_context_destroy(third);
    sulfur_audio_context_destroy(first);
}

static void test_shared_backend_descriptor(void **state)
{
    (void)state;
    test_backend_probe probe = {.connect_result = SULFUR_STATUS_SUCCESS};
    sulfur_audio_backend backend = test_backend(&probe);
    sulfur_audio_context *first = NULL;
    sulfur_audio_context *second = NULL;
    assert_int_equal(sulfur_audio_context_create(&first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_context_create(&second), SULFUR_STATUS_SUCCESS);

    assert_int_equal(sulfur_audio_backend_initialize(first, &backend), SULFUR_STATUS_SUCCESS);
    void *first_state = probe.last_state;
    assert_int_equal(sulfur_audio_backend_initialize(second, &backend), SULFUR_STATUS_SUCCESS);
    void *second_state = probe.last_state;
    assert_ptr_not_equal(first_state, second_state);
    assert_int_equal(probe.live_allocations, 4U);

    probe.last_state = first_state;
    sulfur_audio_context_destroy(first);
    assert_int_equal(probe.live_allocations, 2U);
    assert_ptr_equal(sulfur_audio_context_backend(second), &backend);
    probe.last_state = second_state;
    sulfur_audio_context_destroy(second);
    assert_int_equal(probe.shutdown_calls, 2U);
    assert_int_equal(probe.live_allocations, 0U);
}

static void assert_test_devices(const sulfur_audio_context *context)
{
    size_t count = 0U;
    assert_int_equal(sulfur_audio_device_count(context, &count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 3U);
    sulfur_audio_device_information info;
    for (size_t index = 0U; index < count; index++) {
        assert_int_equal(sulfur_audio_device_at(context, index, &info), SULFUR_STATUS_SUCCESS);
        assert_int_equal(info.id, test_devices[index].id);
        assert_string_equal(info.name, test_devices[index].name);
        assert_ptr_not_equal(info.name, test_devices[index].name);
        assert_string_equal(info.description, test_devices[index].description != NULL
                                                  ? test_devices[index].description
                                                  : test_devices[index].name);
        assert_int_equal(info.directions, test_devices[index].directions);
        assert_int_equal(info.default_directions, test_devices[index].default_directions);
    }
    assert_int_equal(sulfur_audio_device_at(context, count, &info), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_audio_device_get(context, 7U, &info), SULFUR_STATUS_SUCCESS);
    assert_string_equal(info.name, "headset");
    assert_int_equal(sulfur_audio_device_get(context, 8U, &info), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_device_discovery(void **state)
{
    (void)state;
    char name[] = "speakers";
    sulfur_audio_device_information devices[3];
    memcpy(devices, test_devices, sizeof(devices));
    devices[0].name = name;
    test_backend_probe probe = {.connect_result = SULFUR_STATUS_SUCCESS, .devices = devices, .device_count = 3U};
    sulfur_audio_backend backend = test_backend(&probe);
    sulfur_audio_context *context = NULL;
    assert_int_equal(sulfur_audio_context_create(&context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_backend_initialize(context, &backend), SULFUR_STATUS_SUCCESS);

    size_t count = 1U;
    assert_int_equal(sulfur_audio_device_count(context, &count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 0U);
    assert_int_equal(probe.enumerate_calls, 0U);

    assert_int_equal(sulfur_audio_device_refresh(context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(probe.enumerate_calls, 1U);
    name[0] = 'X';
    devices[0].name = test_devices[0].name;
    assert_test_devices(context);

    probe.device_count = 1U;
    assert_int_equal(sulfur_audio_device_refresh(context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_device_count(context, &count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 1U);

    assert_int_equal(sulfur_audio_backend_shutdown(context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_device_count(context, &count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 0U);

    probe.device_count = 3U;
    assert_int_equal(sulfur_audio_backend_initialize(context, &backend), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_device_refresh(context), SULFUR_STATUS_SUCCESS);
    sulfur_audio_context_destroy(context);
    assert_int_equal(probe.live_allocations, 0U);
}

static void test_failed_refresh_keeps_snapshot(void **state)
{
    (void)state;
    sulfur_audio_device_information devices[4];
    memcpy(devices, test_devices, sizeof(test_devices));
    test_backend_probe probe = {.connect_result = SULFUR_STATUS_SUCCESS, .devices = devices, .device_count = 3U};
    sulfur_audio_backend backend = test_backend(&probe);
    sulfur_audio_context *context = NULL;
    assert_int_equal(sulfur_audio_context_create(&context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_backend_initialize(context, &backend), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_device_refresh(context), SULFUR_STATUS_SUCCESS);

    probe.enumerate_result = SULFUR_STATUS_ENUMERATION_FAILED;
    assert_int_equal(sulfur_audio_device_refresh(context), SULFUR_STATUS_ENUMERATION_FAILED);
    assert_test_devices(context);
    probe.enumerate_result = SULFUR_STATUS_SUCCESS;

    const sulfur_audio_device_information invalid[] = {
        {.id = 1U, .name = NULL, .directions = SULFUR_AUDIO_DEVICE_PLAYBACK},
        {.id = 1U, .name = "silent", .directions = 0U},
        {.id = 1U, .name = "unknown", .directions = 4U},
        {.id = 1U, .name = "capture", .directions = SULFUR_AUDIO_DEVICE_CAPTURE,
         .default_directions = SULFUR_AUDIO_DEVICE_PLAYBACK},
        {.id = 41U, .name = "duplicate", .directions = SULFUR_AUDIO_DEVICE_PLAYBACK},
        {.id = SULFUR_AUDIO_DEFAULT_DEVICE, .name = "reserved", .directions = SULFUR_AUDIO_DEVICE_PLAYBACK},
    };
    probe.device_count = 4U;
    for (size_t index = 0U; index < sizeof(invalid) / sizeof(invalid[0]); index++) {
        devices[3] = invalid[index];
        assert_int_equal(sulfur_audio_device_refresh(context), SULFUR_STATUS_INVALID_ARGUMENT);
        assert_test_devices(context);
    }
    sulfur_audio_context_destroy(context);
    assert_int_equal(probe.live_allocations, 0U);
}

static void test_independent_device_snapshots(void **state)
{
    (void)state;
    test_backend_probe first_probe = {.connect_result = SULFUR_STATUS_SUCCESS, .devices = test_devices,
                                      .device_count = 3U};
    test_backend_probe second_probe = {.connect_result = SULFUR_STATUS_SUCCESS, .devices = &test_devices[1],
                                       .device_count = 1U};
    sulfur_audio_backend first_backend = test_backend(&first_probe);
    sulfur_audio_backend second_backend = test_backend(&second_probe);
    sulfur_audio_context *first = NULL;
    sulfur_audio_context *second = NULL;
    assert_int_equal(sulfur_audio_context_create(&first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_context_create(&second), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_backend_initialize(first, &first_backend), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_backend_initialize(second, &second_backend), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_device_refresh(first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_device_refresh(second), SULFUR_STATUS_SUCCESS);

    sulfur_audio_device_information info;
    assert_int_equal(sulfur_audio_device_get(second, 41U, &info), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_device_get(second, 42U, &info), SULFUR_STATUS_SUCCESS);
    sulfur_audio_context_destroy(second);
    assert_test_devices(first);
    assert_int_equal(first_probe.enumerate_calls, 1U);
    sulfur_audio_context_destroy(first);
}

static sulfur_audio_format stereo_format(sulfur_audio_sample_type sample_type, sulfur_audio_sample_layout layout)
{
    return (sulfur_audio_format){
        .sample_type = sample_type,
        .layout = layout,
        .sample_rate = 48000U,
        .channel_count = 2U,
        .channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT, SULFUR_AUDIO_CHANNEL_FRONT_RIGHT},
    };
}

static sulfur_audio_context *playback_context(test_backend_probe *probe, sulfur_audio_backend *backend)
{
    probe->devices = test_devices;
    probe->device_count = 3U;
    *backend = test_backend(probe);
    sulfur_audio_context *context = NULL;
    assert_int_equal(sulfur_audio_context_create(&context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_backend_initialize(context, backend), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_device_refresh(context), SULFUR_STATUS_SUCCESS);
    return context;
}

static void render_timed(test_backend_probe *probe, float *samples, size_t frames, uint64_t presentation_ns)
{
    sulfur_audio_buffer_view view = {.format = stereo_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED),
                                     .planes = {samples}, .frames = frames};
    probe->render(probe->render_target, &view, presentation_ns);
}

static void render_frames(test_backend_probe *probe, float *samples, size_t frames)
{
    render_timed(probe, samples, frames, 0U);
}

static void test_playback_arguments(void **state)
{
    (void)state;
    test_backend_probe probe = {.connect_result = SULFUR_STATUS_SUCCESS};
    sulfur_audio_backend backend;
    sulfur_audio_context *context = playback_context(&probe, &backend);
    sulfur_audio_playback_description desc = {
        .device = SULFUR_AUDIO_DEFAULT_DEVICE,
        .format = stereo_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED),
        .queue_frames = 8U,
    };
    sulfur_audio_stream *stream = (sulfur_audio_stream *)&probe;
    assert_int_equal(sulfur_audio_playback_create(NULL, &desc, &stream), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(stream);
    assert_int_equal(sulfur_audio_playback_create(context, NULL, &stream), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_playback_create(context, &desc, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_playback_description invalid = desc;
    invalid.queue_frames = 0U;
    assert_int_equal(sulfur_audio_playback_create(context, &invalid, &stream), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = desc;
    invalid.format.sample_rate = 0U;
    assert_int_equal(sulfur_audio_playback_create(context, &invalid, &stream), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = desc;
    invalid.device = 42U;
    assert_int_equal(sulfur_audio_playback_create(context, &invalid, &stream), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid.device = 99U;
    assert_int_equal(sulfur_audio_playback_create(context, &invalid, &stream), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(probe.open_calls, 0U);

    size_t frames = 0U;
    sulfur_audio_format format;
    assert_int_equal(sulfur_audio_stream_start(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_stop(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_get_format(NULL, &format), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_writable(NULL, &frames), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_write(NULL, NULL, &frames), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_stream_destroy(NULL);

    desc.device = 7U;
    assert_int_equal(sulfur_audio_playback_create(context, &desc, &stream), SULFUR_STATUS_SUCCESS);
    assert_int_equal(probe.opened.device, 7U);
    assert_int_equal(sulfur_audio_stream_get_format(stream, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_writable(stream, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_write(stream, NULL, &frames), SULFUR_STATUS_INVALID_ARGUMENT);
    float samples[4] = {0};
    sulfur_audio_buffer_view other_rate = {.format = desc.format, .planes = {samples}, .frames = 2U};
    other_rate.format.sample_rate = 44100U;
    assert_int_equal(sulfur_audio_stream_write(stream, &other_rate, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_write(stream, &other_rate, &frames), SULFUR_STATUS_UNSUPPORTED);
    sulfur_audio_buffer_view swapped = {.format = desc.format, .planes = {samples}, .frames = 2U};
    swapped.format.channels[0] = SULFUR_AUDIO_CHANNEL_FRONT_RIGHT;
    swapped.format.channels[1] = SULFUR_AUDIO_CHANNEL_FRONT_LEFT;
    assert_int_equal(sulfur_audio_stream_write(stream, &swapped, &frames), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(frames, 0U);
    sulfur_audio_context_destroy(context);
    assert_int_equal(probe.close_calls, 1U);
    assert_int_equal(probe.live_allocations, 0U);
}

static void test_playback_unsupported(void **state)
{
    (void)state;
    sulfur_audio_playback_description desc = {
        .format = stereo_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED),
        .queue_frames = 8U,
    };
    sulfur_audio_context *context = NULL;
    sulfur_audio_stream *stream = NULL;
    assert_int_equal(sulfur_audio_context_create(&context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_playback_create(context, &desc, &stream), SULFUR_STATUS_UNSUPPORTED);

    test_backend_probe probe = {.connect_result = SULFUR_STATUS_SUCCESS};
    sulfur_audio_backend backend = test_backend(&probe);
    sulfur_audio_backend partial = backend;
    partial.close_stream = NULL;
    assert_int_equal(sulfur_audio_backend_initialize(context, &partial), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_backend discovery_only = backend;
    discovery_only.open_playback = NULL;
    discovery_only.open_capture = NULL;
    discovery_only.start_stream = NULL;
    discovery_only.stop_stream = NULL;
    discovery_only.close_stream = NULL;
    assert_int_equal(sulfur_audio_backend_initialize(context, &discovery_only), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_playback_create(context, &desc, &stream), SULFUR_STATUS_UNSUPPORTED);
    assert_null(stream);
    const sulfur_audio_capture_description capture_desc = {.format = desc.format, .queue_frames = 8U};
    assert_int_equal(sulfur_audio_capture_create(context, &capture_desc, &stream), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_backend_shutdown(context), SULFUR_STATUS_SUCCESS);

    assert_int_equal(sulfur_audio_backend_initialize(context, &backend), SULFUR_STATUS_SUCCESS);
    probe.open_result = SULFUR_STATUS_INITIALIZATION_FAILED;
    assert_int_equal(sulfur_audio_playback_create(context, &desc, &stream), SULFUR_STATUS_INITIALIZATION_FAILED);
    assert_null(stream);
    assert_int_equal(probe.close_calls, 0U);
    assert_int_equal(sulfur_audio_backend_shutdown(context), SULFUR_STATUS_SUCCESS);
    probe.open_result = SULFUR_STATUS_SUCCESS;
    sulfur_audio_backend capture_only = backend;
    capture_only.open_playback = NULL;
    assert_int_equal(sulfur_audio_backend_initialize(context, &capture_only), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_playback_create(context, &desc, &stream), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_capture_create(context, &capture_desc, &stream), SULFUR_STATUS_SUCCESS);
    sulfur_audio_stream_destroy(stream);
    assert_int_equal(sulfur_audio_backend_shutdown(context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(probe.close_calls, 1U);
    sulfur_audio_context_destroy(context);
    assert_int_equal(probe.live_allocations, 0U);
}

static void test_playback_queue(void **state)
{
    (void)state;
    test_backend_probe probe = {.connect_result = SULFUR_STATUS_SUCCESS};
    sulfur_audio_backend backend;
    sulfur_audio_context *context = playback_context(&probe, &backend);
    sulfur_audio_playback_description desc = {
        .format = stereo_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED),
        .queue_frames = 8U,
    };
    sulfur_audio_stream *stream = NULL;
    assert_int_equal(sulfur_audio_playback_create(context, &desc, &stream), SULFUR_STATUS_SUCCESS);
    assert_non_null(probe.render);
    sulfur_audio_format format;
    assert_int_equal(sulfur_audio_stream_get_format(stream, &format), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_audio_format_equal(&format, &desc.format));

    size_t frames = 0U;
    assert_int_equal(sulfur_audio_stream_writable(stream, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 8U);

    int16_t left[10];
    int16_t right[10];
    for (size_t frame = 0U; frame < 10U; frame++) {
        left[frame] = (int16_t)(1024 * (int)(frame + 1U));
        right[frame] = (int16_t)(-1024 * (int)(frame + 1U));
    }
    sulfur_audio_buffer_view planar = {.format = stereo_format(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_PLANAR),
                                       .planes = {left, right}, .frames = 5U};
    size_t written = 0U;
    assert_int_equal(sulfur_audio_stream_write(stream, &planar, &written), SULFUR_STATUS_SUCCESS);
    assert_int_equal(written, 5U);
    assert_int_equal(sulfur_audio_stream_writable(stream, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 3U);

    float output[16];
    render_frames(&probe, output, 4U);
    for (size_t frame = 0U; frame < 4U; frame++) {
        assert_float_equal(output[frame * 2U], (float)(frame + 1U) / 32.0f, 0.0f);
        assert_float_equal(output[frame * 2U + 1U], -(float)(frame + 1U) / 32.0f, 0.0f);
    }
    render_frames(&probe, output, 4U);
    assert_float_equal(output[0], 5.0f / 32.0f, 0.0f);
    for (size_t sample = 2U; sample < 8U; sample++) {
        assert_float_equal(output[sample], 0.0f, 0.0f);
    }

    planar.planes[0] = &left[5];
    planar.planes[1] = &right[5];
    assert_int_equal(sulfur_audio_stream_write(stream, &planar, &written), SULFUR_STATUS_SUCCESS);
    assert_int_equal(written, 5U);
    sulfur_audio_buffer_view interleaved = {.format = desc.format, .planes = {output}, .frames = 8U};
    float extra[16] = {0.5f, -0.5f, 0.25f, -0.25f, 0.125f, -0.125f, 1.0f, -1.0f};
    interleaved.planes[0] = extra;
    assert_int_equal(sulfur_audio_stream_write(stream, &interleaved, &written), SULFUR_STATUS_SUCCESS);
    assert_int_equal(written, 3U);
    assert_int_equal(sulfur_audio_stream_writable(stream, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 0U);
    assert_int_equal(sulfur_audio_stream_write(stream, &interleaved, &written), SULFUR_STATUS_SUCCESS);
    assert_int_equal(written, 0U);

    render_frames(&probe, output, 8U);
    for (size_t frame = 0U; frame < 5U; frame++) {
        assert_float_equal(output[frame * 2U], (float)(frame + 6U) / 32.0f, 0.0f);
        assert_float_equal(output[frame * 2U + 1U], -(float)(frame + 6U) / 32.0f, 0.0f);
    }
    for (size_t sample = 0U; sample < 6U; sample++) {
        assert_float_equal(output[10U + sample], extra[sample], 0.0f);
    }
    assert_int_equal(sulfur_audio_stream_writable(stream, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 8U);
    sulfur_audio_stream_destroy(stream);
    assert_int_equal(probe.close_calls, 1U);
    sulfur_audio_context_destroy(context);
    assert_int_equal(probe.live_allocations, 0U);
}

static void test_playback_lifecycle(void **state)
{
    (void)state;
    test_backend_probe probe = {.connect_result = SULFUR_STATUS_SUCCESS};
    sulfur_audio_backend backend;
    sulfur_audio_context *context = playback_context(&probe, &backend);
    sulfur_audio_playback_description desc = {
        .device = 41U,
        .format = stereo_format(SULFUR_AUDIO_SAMPLE_S24, SULFUR_AUDIO_PLANAR),
        .queue_frames = 32U,
    };
    sulfur_audio_stream *first = NULL;
    sulfur_audio_stream *second = NULL;
    assert_int_equal(sulfur_audio_playback_create(context, &desc, &first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_playback_create(context, &desc, &second), SULFUR_STATUS_SUCCESS);
    assert_int_equal(probe.open_calls, 2U);
    assert_int_equal(probe.start_calls, 0U);
    assert_int_equal(sulfur_audio_stream_start(first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_stream_stop(first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_stream_start(second), SULFUR_STATUS_SUCCESS);
    assert_int_equal(probe.start_calls, 2U);
    assert_int_equal(probe.stop_calls, 1U);

    sulfur_audio_stream_destroy(first);
    assert_int_equal(probe.close_calls, 1U);
    assert_int_equal(sulfur_audio_backend_shutdown(context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(probe.close_calls, 2U);
    assert_int_equal(probe.shutdown_calls, 1U);

    assert_int_equal(sulfur_audio_backend_initialize(context, &backend), SULFUR_STATUS_SUCCESS);
    desc.device = SULFUR_AUDIO_DEFAULT_DEVICE;
    assert_int_equal(sulfur_audio_playback_create(context, &desc, &first), SULFUR_STATUS_SUCCESS);
    sulfur_audio_context_destroy(context);
    assert_int_equal(probe.close_calls, 3U);
    assert_int_equal(probe.live_allocations, 0U);
}

static void test_stream_clock(void **state)
{
    (void)state;
    test_backend_probe probe = {.connect_result = SULFUR_STATUS_SUCCESS};
    sulfur_audio_backend backend;
    sulfur_audio_context *context = playback_context(&probe, &backend);
    sulfur_audio_playback_description desc = {
        .format = stereo_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED),
        .queue_frames = 8U,
    };
    sulfur_audio_stream *stream = NULL;
    assert_int_equal(sulfur_audio_playback_create(context, &desc, &stream), SULFUR_STATUS_SUCCESS);
    sulfur_audio_clock clock;
    uint64_t frame = 0U;
    uint64_t time = 0U;
    assert_int_equal(sulfur_audio_stream_get_clock(NULL, &clock), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_get_clock(stream, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_get_clock(stream, &clock), SULFUR_STATUS_SUCCESS);
    assert_false(clock.timed);
    assert_int_equal(clock.sample_rate, 48000U);
    assert_int_equal(clock.rendered_frames, 0U);
    assert_int_equal(sulfur_audio_clock_frame_at(&clock, 1U, &frame), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_audio_clock_time_at(&clock, 0U, &time), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_audio_clock_frame_at(NULL, 1U, &frame), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_clock_frame_at(&clock, 1U, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_clock_time_at(NULL, 0U, &time), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_clock_time_at(&clock, 0U, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_video_sync_result video;
    assert_int_equal(sulfur_audio_video_sync(&clock, 0U, 0U, 0U, 1000U, 0U, &video), SULFUR_STATUS_RESOURCE_BUSY);

    float output[16];
    render_frames(&probe, output, 4U);
    assert_int_equal(sulfur_audio_stream_get_clock(stream, &clock), SULFUR_STATUS_SUCCESS);
    assert_false(clock.timed);
    assert_int_equal(clock.rendered_frames, 4U);
    assert_int_equal(clock.write_frame, 4U);

    const uint64_t start = 5000000000U;
    render_timed(&probe, output, 4U, start);
    render_timed(&probe, output, 8U, start + 83333U);
    assert_int_equal(sulfur_audio_stream_get_clock(stream, &clock), SULFUR_STATUS_SUCCESS);
    assert_true(clock.timed);
    assert_int_equal(clock.frame, 8U);
    assert_int_equal(clock.monotonic_ns, start + 83333U);
    assert_int_equal(clock.rendered_frames, 16U);

    assert_int_equal(sulfur_audio_clock_frame_at(&clock, start + 83333U, &frame), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frame, 8U);
    assert_int_equal(sulfur_audio_clock_frame_at(&clock, start + 83333U + 1000000000U, &frame), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frame, 48008U);
    assert_int_equal(sulfur_audio_clock_frame_at(&clock, start + 83332U, &frame), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frame, 7U);
    assert_int_equal(sulfur_audio_clock_frame_at(&clock, start + 83333U - 166666U, &frame), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frame, 0U);
    assert_int_equal(sulfur_audio_clock_frame_at(&clock, start + 83333U - 166667U, &frame), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_audio_clock_time_at(&clock, 48008U, &time), SULFUR_STATUS_SUCCESS);
    assert_int_equal(time, start + 83333U + 1000000000U);
    assert_int_equal(sulfur_audio_clock_time_at(&clock, 0U, &time), SULFUR_STATUS_SUCCESS);
    assert_int_equal(time, start + 83333U - 166666U);
    const uint64_t video_time = start + 83333U + 1000000000U;
    assert_int_equal(sulfur_audio_video_sync(&clock, 8U, 400000000U, 1400000000U, 40000000U, video_time - 1U,
                                            &video), SULFUR_STATUS_SUCCESS);
    assert_int_equal(video.presentation_ns, video_time);
    assert_int_equal(video.action, SULFUR_AUDIO_VIDEO_HOLD);
    assert_int_equal(sulfur_audio_video_sync(&clock, 8U, 400000000U, 1400000000U, 40000000U, video_time + 39999999U,
                                            &video), SULFUR_STATUS_SUCCESS);
    assert_int_equal(video.action, SULFUR_AUDIO_VIDEO_PRESENT);
    assert_int_equal(sulfur_audio_video_sync(&clock, 8U, 400000000U, 1400000000U, 40000000U, video_time + 40000000U,
                                            &video), SULFUR_STATUS_SUCCESS);
    assert_int_equal(video.action, SULFUR_AUDIO_VIDEO_DROP);
    assert_int_equal(sulfur_audio_video_sync(&clock, 48008U, 1400000000U, 400000000U, 40000000U, start, &video),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(video.presentation_ns, start + 83333U);
    assert_int_equal(sulfur_audio_video_sync(&clock, 8U, 400000000U, 0U, 40000000U, start, &video),
                     SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_audio_clock_time_at(&clock, UINT64_MAX, &time), SULFUR_STATUS_INVALID_RANGE);
    sulfur_audio_clock early = clock;
    early.monotonic_ns = 10U;
    assert_int_equal(sulfur_audio_clock_time_at(&early, 0U, &time), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_audio_clock_frame_at(&early, UINT64_MAX, &frame), SULFUR_STATUS_SUCCESS);
    early.frame = UINT64_MAX - 1U;
    assert_int_equal(sulfur_audio_clock_frame_at(&early, UINT64_MAX, &frame), SULFUR_STATUS_INVALID_RANGE);
    early.sample_rate = 0U;
    assert_int_equal(sulfur_audio_clock_frame_at(&early, 0U, &frame), SULFUR_STATUS_INVALID_ARGUMENT);

    render_frames(&probe, output, 4U);
    assert_int_equal(sulfur_audio_stream_get_clock(stream, &clock), SULFUR_STATUS_SUCCESS);
    assert_int_equal(clock.frame, 8U);
    assert_int_equal(clock.rendered_frames, 20U);
    sulfur_audio_context_destroy(context);
    assert_int_equal(probe.live_allocations, 0U);
}

static void test_scheduled_write(void **state)
{
    (void)state;
    test_backend_probe probe = {.connect_result = SULFUR_STATUS_SUCCESS};
    sulfur_audio_backend backend;
    sulfur_audio_context *context = playback_context(&probe, &backend);
    sulfur_audio_playback_description desc = {
        .format = stereo_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED),
        .queue_frames = 8U,
    };
    sulfur_audio_stream *stream = NULL;
    assert_int_equal(sulfur_audio_playback_create(context, &desc, &stream), SULFUR_STATUS_SUCCESS);
    float samples[8] = {0.5f, -0.5f, 0.25f, -0.25f, 0.125f, -0.125f, 1.0f, -1.0f};
    sulfur_audio_buffer_view source = {.format = desc.format, .planes = {samples}, .frames = 2U};
    size_t consumed = 99U;
    assert_int_equal(sulfur_audio_stream_write_at(NULL, &source, 0U, &consumed), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(consumed, 0U);
    assert_int_equal(sulfur_audio_stream_write_at(stream, NULL, 0U, &consumed), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(consumed, 0U);
    assert_int_equal(sulfur_audio_stream_write_at(stream, &source, 0U, NULL), SULFUR_STATUS_INVALID_ARGUMENT);

    assert_int_equal(sulfur_audio_stream_write_at(stream, &source, 6U, &consumed), SULFUR_STATUS_SUCCESS);
    assert_int_equal(consumed, 2U);
    sulfur_audio_clock clock;
    assert_int_equal(sulfur_audio_stream_get_clock(stream, &clock), SULFUR_STATUS_SUCCESS);
    assert_int_equal(clock.write_frame, 8U);
    float output[16];
    memset(output, 0xff, sizeof(output));
    render_frames(&probe, output, 8U);
    for (size_t sample = 0U; sample < 12U; sample++) {
        assert_float_equal(output[sample], 0.0f, 0.0f);
    }
    assert_float_equal(output[12], 0.5f, 0.0f);
    assert_float_equal(output[15], -0.25f, 0.0f);

    source.frames = 4U;
    assert_int_equal(sulfur_audio_stream_write_at(stream, &source, 5U, &consumed), SULFUR_STATUS_SUCCESS);
    assert_int_equal(consumed, 4U);
    assert_int_equal(sulfur_audio_stream_get_clock(stream, &clock), SULFUR_STATUS_SUCCESS);
    assert_int_equal(clock.write_frame, 9U);
    assert_int_equal(sulfur_audio_stream_write_at(stream, &source, 2U, &consumed), SULFUR_STATUS_SUCCESS);
    assert_int_equal(consumed, 4U);
    assert_int_equal(sulfur_audio_stream_get_clock(stream, &clock), SULFUR_STATUS_SUCCESS);
    assert_int_equal(clock.write_frame, 9U);

    assert_int_equal(sulfur_audio_stream_write_at(stream, &source, 29U, &consumed), SULFUR_STATUS_SUCCESS);
    assert_int_equal(consumed, 0U);
    assert_int_equal(sulfur_audio_stream_get_clock(stream, &clock), SULFUR_STATUS_SUCCESS);
    assert_int_equal(clock.write_frame, 16U);
    render_frames(&probe, output, 8U);
    assert_float_equal(output[0], 1.0f, 0.0f);
    assert_float_equal(output[1], -1.0f, 0.0f);
    assert_int_equal(sulfur_audio_stream_write_at(stream, &source, 29U, &consumed), SULFUR_STATUS_SUCCESS);
    assert_int_equal(consumed, 0U);
    render_frames(&probe, output, 8U);
    assert_int_equal(sulfur_audio_stream_write_at(stream, &source, 29U, &consumed), SULFUR_STATUS_SUCCESS);
    assert_int_equal(consumed, 3U);
    assert_int_equal(sulfur_audio_stream_get_clock(stream, &clock), SULFUR_STATUS_SUCCESS);
    assert_int_equal(clock.write_frame, 32U);
    render_frames(&probe, output, 8U);
    for (size_t sample = 0U; sample < 10U; sample++) {
        assert_float_equal(output[sample], 0.0f, 0.0f);
    }
    assert_float_equal(output[10], 0.5f, 0.0f);
    assert_float_equal(output[14], 0.125f, 0.0f);

    render_frames(&probe, output, 8U);
    assert_int_equal(sulfur_audio_stream_get_clock(stream, &clock), SULFUR_STATUS_SUCCESS);
    assert_int_equal(clock.rendered_frames, 40U);
    assert_int_equal(clock.write_frame, 40U);
    source.frames = 1U;
    size_t written = 0U;
    assert_int_equal(sulfur_audio_stream_write(stream, &source, &written), SULFUR_STATUS_SUCCESS);
    assert_int_equal(written, 1U);
    assert_int_equal(sulfur_audio_stream_get_clock(stream, &clock), SULFUR_STATUS_SUCCESS);
    assert_int_equal(clock.write_frame, 41U);
    sulfur_audio_context_destroy(context);
    assert_int_equal(probe.live_allocations, 0U);
}

static void test_offline_render(void **state)
{
    (void)state;
    sulfur_audio_context *context = NULL;
    assert_int_equal(sulfur_audio_context_create(&context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_backend_initialize(context, sulfur_audio_offline_backend()), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(sulfur_audio_context_backend(context), sulfur_audio_offline_backend());
    size_t count = 99U;
    assert_int_equal(sulfur_audio_device_refresh(context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_device_count(context, &count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 0U);
    sulfur_audio_playback_description desc = {
        .format = stereo_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED),
        .queue_frames = 8U,
    };
    sulfur_audio_stream *stream = NULL;
    assert_int_equal(sulfur_audio_playback_create(context, &desc, &stream), SULFUR_STATUS_SUCCESS);

    int16_t left[8];
    int16_t right[8];
    sulfur_audio_buffer_view destination = {
        .format = stereo_format(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_PLANAR),
        .planes = {left, right},
        .frames = 8U,
    };
    assert_int_equal(sulfur_audio_offline_render(NULL, &destination), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_offline_render(stream, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_offline_render(stream, &destination), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_start(stream), SULFUR_STATUS_SUCCESS);
    sulfur_audio_buffer_view invalid = destination;
    invalid.planes[1] = NULL;
    assert_int_equal(sulfur_audio_offline_render(stream, &invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_buffer_view resampled = destination;
    resampled.format.sample_rate = 44100U;
    assert_int_equal(sulfur_audio_offline_render(stream, &resampled), SULFUR_STATUS_UNSUPPORTED);

    float samples[4] = {0.5f, -0.5f, 0.25f, -0.25f};
    sulfur_audio_buffer_view source = {.format = desc.format, .planes = {samples}, .frames = 2U};
    size_t consumed = 0U;
    assert_int_equal(sulfur_audio_stream_write(stream, &source, &consumed), SULFUR_STATUS_SUCCESS);
    assert_int_equal(consumed, 2U);
    assert_int_equal(sulfur_audio_stream_write_at(stream, &source, 5U, &consumed), SULFUR_STATUS_SUCCESS);
    assert_int_equal(consumed, 2U);
    memset(left, 0x7f, sizeof(left));
    memset(right, 0x7f, sizeof(right));
    assert_int_equal(sulfur_audio_offline_render(stream, &destination), SULFUR_STATUS_SUCCESS);
    const int16_t expected_left[8] = {16384, 8192, 0, 0, 0, 16384, 8192, 0};
    const int16_t expected_right[8] = {-16384, -8192, 0, 0, 0, -16384, -8192, 0};
    assert_memory_equal(left, expected_left, sizeof(left));
    assert_memory_equal(right, expected_right, sizeof(right));

    sulfur_audio_clock clock;
    assert_int_equal(sulfur_audio_stream_get_clock(stream, &clock), SULFUR_STATUS_SUCCESS);
    assert_false(clock.timed);
    assert_int_equal(clock.rendered_frames, 8U);
    assert_int_equal(clock.write_frame, 8U);

    float block[960];
    sulfur_audio_buffer_view output = {.format = desc.format, .planes = {block}, .frames = 480U};
    for (unsigned rendered = 0U; rendered < 1000U; rendered++) {
        assert_int_equal(sulfur_audio_offline_render(stream, &output), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_audio_stream_write_at(stream, &source, 480008U, &consumed), SULFUR_STATUS_SUCCESS);
    assert_int_equal(consumed, 2U);
    assert_int_equal(sulfur_audio_offline_render(stream, &output), SULFUR_STATUS_SUCCESS);
    assert_float_equal(block[0], 0.5f, 0.0f);
    assert_float_equal(block[3], -0.25f, 0.0f);
    assert_float_equal(block[4], 0.0f, 0.0f);
    assert_int_equal(sulfur_audio_stream_get_clock(stream, &clock), SULFUR_STATUS_SUCCESS);
    assert_int_equal(clock.rendered_frames, 480488U);

    assert_int_equal(sulfur_audio_stream_stop(stream), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_offline_render(stream, &output), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_get_clock(stream, &clock), SULFUR_STATUS_SUCCESS);
    assert_int_equal(clock.rendered_frames, 480488U);
    sulfur_audio_context_destroy(context);
}

static void capture_timed(test_backend_probe *probe, float *samples, size_t frames, uint64_t capture_ns)
{
    sulfur_audio_buffer_view view = {.format = stereo_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED),
                                     .planes = {samples}, .frames = frames};
    probe->capture(probe->capture_target, &view, capture_ns);
}

static void expect_device_event(sulfur_audio_context *context, sulfur_audio_device_event_type type,
                                sulfur_audio_device_id device, uint32_t directions)
{
    sulfur_audio_device_event event = {0};
    bool available = false;
    assert_int_equal(sulfur_audio_device_poll_event(context, &event, &available), SULFUR_STATUS_SUCCESS);
    assert_true(available);
    assert_int_equal(event.type, type);
    assert_int_equal(event.device, device);
    assert_int_equal(event.directions, directions);
}

static void expect_no_device_event(sulfur_audio_context *context)
{
    sulfur_audio_device_event event = {0};
    bool available = true;
    assert_int_equal(sulfur_audio_device_poll_event(context, &event, &available), SULFUR_STATUS_SUCCESS);
    assert_false(available);
}

static void expect_stream_state(const sulfur_audio_stream *stream, sulfur_audio_stream_state expected)
{
    sulfur_audio_stream_state state = 0;
    assert_int_equal(sulfur_audio_stream_get_state(stream, &state), SULFUR_STATUS_SUCCESS);
    assert_int_equal(state, expected);
}

static void test_device_events(void **state)
{
    (void)state;
    test_backend_probe probe = {.connect_result = SULFUR_STATUS_SUCCESS, .devices = test_devices, .device_count = 3U};
    sulfur_audio_backend backend = test_backend(&probe);
    sulfur_audio_context *context = NULL;
    assert_int_equal(sulfur_audio_context_create(&context), SULFUR_STATUS_SUCCESS);
    sulfur_audio_device_event event;
    bool available = true;
    assert_int_equal(sulfur_audio_device_poll_event(NULL, &event, &available), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_false(available);
    assert_int_equal(sulfur_audio_device_poll_event(context, NULL, &available), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_device_poll_event(context, &event, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    expect_no_device_event(context);

    probe.watch_result = SULFUR_STATUS_INITIALIZATION_FAILED;
    assert_int_equal(sulfur_audio_backend_initialize(context, &backend), SULFUR_STATUS_INITIALIZATION_FAILED);
    assert_null(sulfur_audio_context_backend(context));
    assert_int_equal(probe.shutdown_calls, 1U);
    assert_int_equal(probe.live_allocations, 0U);
    probe.watch_result = SULFUR_STATUS_SUCCESS;
    assert_int_equal(sulfur_audio_backend_initialize(context, &backend), SULFUR_STATUS_SUCCESS);
    assert_non_null(probe.devices_changed);
    assert_ptr_equal(probe.devices_changed_target, context);
    expect_no_device_event(context);
    assert_int_equal(probe.enumerate_calls, 0U);

    probe.devices_changed(probe.devices_changed_target);
    expect_device_event(context, SULFUR_AUDIO_DEVICE_ADDED, 41U, SULFUR_AUDIO_DEVICE_PLAYBACK);
    assert_int_equal(probe.enumerate_calls, 1U);
    expect_device_event(context, SULFUR_AUDIO_DEVICE_ADDED, 42U, SULFUR_AUDIO_DEVICE_CAPTURE);
    expect_device_event(context, SULFUR_AUDIO_DEVICE_ADDED, 7U,
                        SULFUR_AUDIO_DEVICE_PLAYBACK | SULFUR_AUDIO_DEVICE_CAPTURE);
    expect_device_event(context, SULFUR_AUDIO_DEVICE_DEFAULT_CHANGED, 41U, SULFUR_AUDIO_DEVICE_PLAYBACK);
    expect_device_event(context, SULFUR_AUDIO_DEVICE_DEFAULT_CHANGED, 7U, SULFUR_AUDIO_DEVICE_CAPTURE);
    expect_no_device_event(context);
    assert_int_equal(probe.enumerate_calls, 1U);
    assert_int_equal(sulfur_audio_device_refresh(context), SULFUR_STATUS_SUCCESS);
    expect_no_device_event(context);

    sulfur_audio_format format = stereo_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED);
    sulfur_audio_playback_description desc = {.device = 7U, .format = format, .queue_frames = 8U};
    sulfur_audio_stream *headset = NULL;
    sulfur_audio_stream *fallback = NULL;
    sulfur_audio_stream *microphone = NULL;
    assert_int_equal(sulfur_audio_playback_create(context, &desc, &headset), SULFUR_STATUS_SUCCESS);
    desc.device = SULFUR_AUDIO_DEFAULT_DEVICE;
    assert_int_equal(sulfur_audio_playback_create(context, &desc, &fallback), SULFUR_STATUS_SUCCESS);
    const sulfur_audio_capture_description capture = {.device = 7U, .format = format, .queue_frames = 8U};
    assert_int_equal(sulfur_audio_capture_create(context, &capture, &microphone), SULFUR_STATUS_SUCCESS);
    sulfur_audio_stream_state stream_state;
    sulfur_audio_device_id device = 99U;
    assert_int_equal(sulfur_audio_stream_get_state(NULL, &stream_state), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_get_state(headset, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_get_device(NULL, &device), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_get_device(headset, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_get_device(headset, &device), SULFUR_STATUS_SUCCESS);
    assert_int_equal(device, 7U);
    expect_stream_state(headset, SULFUR_AUDIO_STREAM_STOPPED);
    assert_int_equal(sulfur_audio_stream_start(headset), SULFUR_STATUS_SUCCESS);
    expect_stream_state(headset, SULFUR_AUDIO_STREAM_RUNNING);
    float samples[4] = {0.5f, -0.5f, 0.25f, -0.25f};
    sulfur_audio_buffer_view source = {.format = format, .planes = {samples}, .frames = 2U};
    size_t written = 0U;
    assert_int_equal(sulfur_audio_stream_write(headset, &source, &written), SULFUR_STATUS_SUCCESS);
    assert_int_equal(written, 2U);

    const sulfur_audio_device_information replugged[] = {
        {.id = 41U, .name = "speakers", .directions = SULFUR_AUDIO_DEVICE_PLAYBACK,
         .default_directions = SULFUR_AUDIO_DEVICE_PLAYBACK},
        {.id = 42U, .name = "microphone", .directions = SULFUR_AUDIO_DEVICE_CAPTURE,
         .default_directions = SULFUR_AUDIO_DEVICE_CAPTURE},
    };
    probe.devices = replugged;
    probe.device_count = 2U;
    probe.devices_changed(probe.devices_changed_target);
    expect_device_event(context, SULFUR_AUDIO_DEVICE_REMOVED, 7U,
                        SULFUR_AUDIO_DEVICE_PLAYBACK | SULFUR_AUDIO_DEVICE_CAPTURE);
    expect_device_event(context, SULFUR_AUDIO_DEVICE_DEFAULT_CHANGED, 42U, SULFUR_AUDIO_DEVICE_CAPTURE);
    expect_no_device_event(context);
    expect_stream_state(headset, SULFUR_AUDIO_STREAM_DISCONNECTED);
    expect_stream_state(microphone, SULFUR_AUDIO_STREAM_DISCONNECTED);
    expect_stream_state(fallback, SULFUR_AUDIO_STREAM_STOPPED);

    assert_int_equal(sulfur_audio_stream_reconnect(NULL, 41U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_reconnect(headset, 7U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_reconnect(headset, 42U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_reconnect(microphone, 41U), SULFUR_STATUS_INVALID_ARGUMENT);
    unsigned opened = probe.open_calls;
    unsigned closed = probe.close_calls;
    unsigned started = probe.start_calls;
    assert_int_equal(sulfur_audio_stream_reconnect(headset, 41U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(probe.close_calls, closed + 1U);
    assert_int_equal(probe.open_calls, opened + 1U);
    assert_int_equal(probe.start_calls, started + 1U);
    assert_int_equal(probe.opened.device, 41U);
    assert_int_equal(probe.opened.queue_frames, 8U);
    assert_true(sulfur_audio_format_equal(&probe.opened.format, &format));
    assert_ptr_equal(probe.render_target, headset);
    expect_stream_state(headset, SULFUR_AUDIO_STREAM_RUNNING);
    assert_int_equal(sulfur_audio_stream_get_device(headset, &device), SULFUR_STATUS_SUCCESS);
    assert_int_equal(device, 41U);
    float block[8] = {0};
    render_frames(&probe, block, 4U);
    assert_float_equal(block[0], 0.5f, 0.0f);
    assert_float_equal(block[3], -0.25f, 0.0f);
    assert_float_equal(block[4], 0.0f, 0.0f);

    probe.lost(probe.render_target);
    expect_stream_state(headset, SULFUR_AUDIO_STREAM_DISCONNECTED);
    probe.open_result = SULFUR_STATUS_INITIALIZATION_FAILED;
    closed = probe.close_calls;
    assert_int_equal(sulfur_audio_stream_reconnect(headset, SULFUR_AUDIO_DEFAULT_DEVICE),
                     SULFUR_STATUS_INITIALIZATION_FAILED);
    assert_int_equal(probe.close_calls, closed + 1U);
    expect_stream_state(headset, SULFUR_AUDIO_STREAM_DISCONNECTED);
    started = probe.start_calls;
    assert_int_equal(sulfur_audio_stream_stop(headset), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_stream_start(headset), SULFUR_STATUS_SUCCESS);
    assert_int_equal(probe.start_calls, started);
    probe.open_result = SULFUR_STATUS_SUCCESS;
    assert_int_equal(sulfur_audio_stream_reconnect(headset, SULFUR_AUDIO_DEFAULT_DEVICE), SULFUR_STATUS_SUCCESS);
    assert_int_equal(probe.start_calls, started + 1U);
    expect_stream_state(headset, SULFUR_AUDIO_STREAM_RUNNING);
    assert_int_equal(sulfur_audio_stream_reconnect(microphone, 42U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(probe.captured.device, 42U);
    expect_stream_state(microphone, SULFUR_AUDIO_STREAM_STOPPED);

    probe.open_result = SULFUR_STATUS_INITIALIZATION_FAILED;
    assert_int_equal(sulfur_audio_stream_reconnect(fallback, SULFUR_AUDIO_DEFAULT_DEVICE),
                     SULFUR_STATUS_INITIALIZATION_FAILED);
    closed = probe.close_calls;
    sulfur_audio_stream_destroy(fallback);
    assert_int_equal(probe.close_calls, closed);

    probe.devices = test_devices;
    probe.device_count = 3U;
    probe.enumerate_result = SULFUR_STATUS_ENUMERATION_FAILED;
    probe.devices_changed(probe.devices_changed_target);
    assert_int_equal(sulfur_audio_device_poll_event(context, &event, &available), SULFUR_STATUS_ENUMERATION_FAILED);
    assert_false(available);
    probe.enumerate_result = SULFUR_STATUS_SUCCESS;
    expect_device_event(context, SULFUR_AUDIO_DEVICE_ADDED, 7U,
                        SULFUR_AUDIO_DEVICE_PLAYBACK | SULFUR_AUDIO_DEVICE_CAPTURE);
    expect_device_event(context, SULFUR_AUDIO_DEVICE_DEFAULT_CHANGED, 7U, SULFUR_AUDIO_DEVICE_CAPTURE);
    expect_no_device_event(context);

    probe.device_count = 0U;
    assert_int_equal(sulfur_audio_device_refresh(context), SULFUR_STATUS_SUCCESS);
    probe.devices_changed(probe.devices_changed_target);
    assert_int_equal(sulfur_audio_backend_shutdown(context), SULFUR_STATUS_SUCCESS);
    expect_no_device_event(context);
    sulfur_audio_context_destroy(context);
    assert_int_equal(probe.live_allocations, 0U);
}

static void test_capture_queue(void **state)
{
    (void)state;
    test_backend_probe probe = {.connect_result = SULFUR_STATUS_SUCCESS};
    sulfur_audio_backend backend;
    sulfur_audio_context *context = playback_context(&probe, &backend);
    sulfur_audio_capture_description desc = {
        .device = 41U,
        .format = stereo_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED),
        .queue_frames = 8U,
    };
    sulfur_audio_stream *stream = (sulfur_audio_stream *)&probe;
    assert_int_equal(sulfur_audio_capture_create(NULL, &desc, &stream), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(stream);
    assert_int_equal(sulfur_audio_capture_create(context, NULL, &stream), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_capture_create(context, &desc, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_capture_create(context, &desc, &stream), SULFUR_STATUS_INVALID_ARGUMENT);
    desc.device = 99U;
    assert_int_equal(sulfur_audio_capture_create(context, &desc, &stream), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_playback_description playback = {.device = 42U, .format = desc.format, .queue_frames = 8U};
    assert_int_equal(sulfur_audio_playback_create(context, &playback, &stream), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(probe.open_calls, 0U);
    desc.device = 42U;
    assert_int_equal(sulfur_audio_capture_create(context, &desc, &stream), SULFUR_STATUS_SUCCESS);
    assert_int_equal(probe.captured.device, 42U);
    assert_int_equal(probe.captured.queue_frames, 8U);
    assert_null(probe.render);

    size_t frames = 99U;
    float samples[16] = {0};
    sulfur_audio_buffer_view view = {.format = desc.format, .planes = {samples}, .frames = 2U};
    assert_int_equal(sulfur_audio_stream_writable(stream, &frames), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_write(stream, &view, &frames), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_write_at(stream, &view, 0U, &frames), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_destination *destination = NULL;
    assert_int_equal(sulfur_audio_destination_create_stream(stream, 4U, &destination),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_readable(NULL, &frames), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_readable(stream, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_read(NULL, &view, &frames), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_read(stream, NULL, &frames), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_read(stream, &view, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_buffer_view other_rate = view;
    other_rate.format.sample_rate = 44100U;
    assert_int_equal(sulfur_audio_stream_read(stream, &other_rate, &frames), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_stream_readable(stream, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 0U);
    assert_int_equal(sulfur_audio_stream_read(stream, &view, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 0U);

    assert_int_equal(sulfur_audio_stream_start(stream), SULFUR_STATUS_SUCCESS);
    for (unsigned index = 0U; index < 12U; index++) {
        samples[index] = (float)(index + 1U);
    }
    capture_timed(&probe, samples, 6U, 5000U);
    assert_int_equal(sulfur_audio_stream_readable(stream, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 6U);
    int16_t left[4];
    int16_t right[4];
    sulfur_audio_buffer_view planar = {.format = stereo_format(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_PLANAR),
                                       .planes = {left, right}, .frames = 4U};
    float scaled[12] = {0.5f, -0.5f, 0.25f, -0.25f, 0.125f, -0.125f};
    capture_timed(&probe, scaled, 0U, 6000U);
    assert_int_equal(sulfur_audio_stream_read(stream, &view, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 2U);
    assert_float_equal(samples[0], 1.0f, 0.0f);
    assert_float_equal(samples[3], 4.0f, 0.0f);

    sulfur_audio_clock clock;
    assert_int_equal(sulfur_audio_stream_get_clock(stream, &clock), SULFUR_STATUS_SUCCESS);
    assert_true(clock.timed);
    assert_int_equal(clock.frame, 0U);
    assert_int_equal(clock.monotonic_ns, 5000U);
    assert_int_equal(clock.rendered_frames, 6U);
    assert_int_equal(clock.write_frame, 2U);
    assert_int_equal(clock.dropped_frames, 0U);

    capture_timed(&probe, scaled, 6U, 7000U);
    assert_int_equal(sulfur_audio_stream_get_clock(stream, &clock), SULFUR_STATUS_SUCCESS);
    assert_int_equal(clock.frame, 6U);
    assert_int_equal(clock.monotonic_ns, 7000U);
    assert_int_equal(clock.rendered_frames, 10U);
    assert_int_equal(clock.dropped_frames, 2U);
    assert_int_equal(sulfur_audio_stream_readable(stream, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 8U);
    assert_int_equal(sulfur_audio_stream_read(stream, &planar, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 4U);
    assert_int_equal(sulfur_audio_stream_read(stream, &planar, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 4U);
    assert_int_equal(left[0], 16384);
    assert_int_equal(right[1], -8192);
    assert_int_equal(sulfur_audio_stream_readable(stream, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 0U);
    assert_int_equal(sulfur_audio_stream_get_clock(stream, &clock), SULFUR_STATUS_SUCCESS);
    assert_int_equal(clock.write_frame, 10U);
    assert_int_equal(sulfur_audio_stream_stop(stream), SULFUR_STATUS_SUCCESS);
    assert_int_equal(probe.stop_calls, 1U);
    sulfur_audio_stream_destroy(stream);
    assert_int_equal(probe.close_calls, 1U);
    sulfur_audio_context_destroy(context);
    assert_int_equal(probe.live_allocations, 0U);
}

static void test_offline_capture(void **state)
{
    (void)state;
    sulfur_audio_context *context = NULL;
    assert_int_equal(sulfur_audio_context_create(&context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_backend_initialize(context, sulfur_audio_offline_backend()), SULFUR_STATUS_SUCCESS);
    const sulfur_audio_capture_description desc = {
        .format = stereo_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_PLANAR),
        .queue_frames = 4U,
    };
    sulfur_audio_stream *stream = NULL;
    assert_int_equal(sulfur_audio_capture_create(context, &desc, &stream), SULFUR_STATUS_SUCCESS);
    int16_t samples[6] = {16384, -16384, 8192, -8192, 0, 0};
    sulfur_audio_buffer_view source = {.format = stereo_format(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_INTERLEAVED),
                                       .planes = {samples}, .frames = 3U};
    assert_int_equal(sulfur_audio_offline_capture(NULL, &source), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_offline_capture(stream, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_offline_capture(stream, &source), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_offline_render(stream, &source), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_start(stream), SULFUR_STATUS_SUCCESS);
    sulfur_audio_buffer_view resampled = source;
    resampled.format.sample_rate = 44100U;
    assert_int_equal(sulfur_audio_offline_capture(stream, &resampled), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_offline_capture(stream, &source), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_offline_capture(stream, &source), SULFUR_STATUS_SUCCESS);
    float left[4];
    float right[4];
    sulfur_audio_buffer_view destination = {.format = desc.format, .planes = {left, right}, .frames = 4U};
    size_t frames = 0U;
    assert_int_equal(sulfur_audio_stream_read(stream, &destination, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 4U);
    assert_float_equal(left[0], 0.5f, 0.0f);
    assert_float_equal(right[1], -0.25f, 0.0f);
    assert_float_equal(left[3], 0.5f, 0.0f);
    sulfur_audio_clock clock;
    assert_int_equal(sulfur_audio_stream_get_clock(stream, &clock), SULFUR_STATUS_SUCCESS);
    assert_false(clock.timed);
    assert_int_equal(clock.rendered_frames, 4U);
    assert_int_equal(clock.dropped_frames, 2U);

    sulfur_audio_playback_description playback = {.format = desc.format, .queue_frames = 4U};
    sulfur_audio_stream *output = NULL;
    assert_int_equal(sulfur_audio_playback_create(context, &playback, &output), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_stream_start(output), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_offline_capture(output, &source), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_read(output, &destination, &frames), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_stream_readable(output, &frames), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_context_destroy(context);
}

static void test_offline_render_requires_offline_stream(void **state)
{
    (void)state;
    test_backend_probe probe = {.connect_result = SULFUR_STATUS_SUCCESS};
    sulfur_audio_backend backend;
    sulfur_audio_context *context = playback_context(&probe, &backend);
    sulfur_audio_playback_description desc = {
        .format = stereo_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED),
        .queue_frames = 8U,
    };
    sulfur_audio_stream *stream = NULL;
    assert_int_equal(sulfur_audio_playback_create(context, &desc, &stream), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_stream_start(stream), SULFUR_STATUS_SUCCESS);
    float block[16];
    sulfur_audio_buffer_view output = {.format = desc.format, .planes = {block}, .frames = 8U};
    assert_int_equal(sulfur_audio_offline_render(stream, &output), SULFUR_STATUS_UNSUPPORTED);
    sulfur_audio_clock clock;
    assert_int_equal(sulfur_audio_stream_get_clock(stream, &clock), SULFUR_STATUS_SUCCESS);
    assert_int_equal(clock.rendered_frames, 0U);
    sulfur_audio_context_destroy(context);
    assert_int_equal(probe.live_allocations, 0U);
}

static const sulfur_audio_channel mono_channel[] = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER};

static sulfur_audio_format mono_format(sulfur_audio_sample_type sample_type, sulfur_audio_sample_layout layout)
{
    sulfur_audio_format format = {.sample_type = sample_type, .layout = layout, .sample_rate = 48000U,
                                  .channel_count = 1U};
    format.channels[0] = mono_channel[0];
    return format;
}

static void test_resource_sharing(void **state)
{
    (void)state;
    int16_t samples[4] = {16384, -16384, 8192, -8192};
    sulfur_audio_buffer_view view = {.format = stereo_format(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_INTERLEAVED),
                                     .planes = {samples}, .frames = 2U};
    sulfur_audio_resource *resource = NULL;
    assert_int_equal(sulfur_audio_resource_create(&view, &resource), SULFUR_STATUS_SUCCESS);
    samples[0] = 0;
    sulfur_audio_buffer_view stored;
    assert_int_equal(sulfur_audio_resource_get_view(resource, &stored), SULFUR_STATUS_SUCCESS);
    assert_int_equal(stored.frames, 2U);
    assert_true(sulfur_audio_format_equal(&stored.format, &view.format));
    assert_ptr_not_equal(stored.planes[0], samples);
    assert_int_equal(((int16_t *)stored.planes[0])[0], 16384);

    sulfur_audio_resource *reference = NULL;
    assert_int_equal(sulfur_audio_resource_retain(resource, &reference), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(reference, resource);
    sulfur_audio_source *first = NULL;
    sulfur_audio_source *second = NULL;
    assert_int_equal(sulfur_audio_source_create_resource(resource, &first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_source_create_resource(resource, &second), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(reference);
    sulfur_audio_resource_destroy(resource);

    float output[4] = {0};
    sulfur_audio_buffer_view destination = {.format = stereo_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED),
                                            .planes = {output}, .frames = 1U};
    size_t frames = 0U;
    assert_int_equal(sulfur_audio_source_read(first, &destination, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 1U);
    assert_float_equal(output[0], 0.5f, 0.0f);
    destination.frames = 2U;
    assert_int_equal(sulfur_audio_source_read(second, &destination, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 2U);
    assert_float_equal(output[0], 0.5f, 0.0f);
    assert_float_equal(output[3], -0.25f, 0.0f);
    assert_int_equal(sulfur_audio_source_read(first, &destination, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 1U);
    assert_float_equal(output[0], 0.25f, 0.0f);
    sulfur_audio_format format;
    assert_int_equal(sulfur_audio_source_get_format(first, &format), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_audio_format_equal(&format, &view.format));
    sulfur_audio_source_destroy(first);
    sulfur_audio_source_destroy(second);
    sulfur_audio_source_destroy(NULL);
    sulfur_audio_resource_destroy(NULL);

    view.frames = 0U;
    resource = (sulfur_audio_resource *)1;
    assert_int_equal(sulfur_audio_resource_create(&view, &resource), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(resource);
    view.frames = 1U;
    view.planes[0] = NULL;
    assert_int_equal(sulfur_audio_resource_create(&view, &resource), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_resource_create(NULL, &resource), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_resource_retain(NULL, &reference), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_resource_get_view(NULL, &stored), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_source_create_resource(NULL, &first), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(first);
}

static void test_resource_source_looping(void **state)
{
    (void)state;
    float samples[3] = {0.25f, 0.5f, 0.75f};
    sulfur_audio_buffer_view view = {.format = mono_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED),
                                     .planes = {samples}, .frames = 3U};
    sulfur_audio_resource *resource = NULL;
    assert_int_equal(sulfur_audio_resource_create(&view, &resource), SULFUR_STATUS_SUCCESS);
    sulfur_audio_source *source = NULL;
    assert_int_equal(sulfur_audio_source_create_resource(resource, &source), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);

    int16_t output[8] = {0};
    sulfur_audio_buffer_view destination = {.format = mono_format(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_PLANAR),
                                            .planes = {output}, .frames = 8U};
    size_t frames = 0U;
    assert_int_equal(sulfur_audio_source_set_looping(source, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_source_seek(source, 2U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_source_read(source, &destination, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 8U);
    const int16_t looped[8] = {24576, 8192, 16384, 24576, 8192, 16384, 24576, 8192};
    assert_memory_equal(output, looped, sizeof(output));

    assert_int_equal(sulfur_audio_source_set_looping(source, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_source_read(source, &destination, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 2U);
    assert_int_equal(sulfur_audio_source_read(source, &destination, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 0U);
    assert_int_equal(sulfur_audio_source_seek(source, 3U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_source_seek(source, 4U), SULFUR_STATUS_INVALID_RANGE);

    sulfur_audio_buffer_view stereo = destination;
    stereo.format = stereo_format(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_INTERLEAVED);
    assert_int_equal(sulfur_audio_source_read(source, &stereo, &frames), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_source_read(NULL, &destination, &frames), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_source_read(source, NULL, &frames), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_source_read(source, &destination, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    destination.planes[0] = NULL;
    assert_int_equal(sulfur_audio_source_read(source, &destination, &frames), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_source_set_looping(NULL, true), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_source_seek(NULL, 0U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_source_get_format(NULL, &view.format), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_source_destroy(source);
}

typedef struct ramp_generator {
    uint64_t length;
    unsigned calls;
    sulfur_status result;
} ramp_generator;

static sulfur_status generate_ramp(void *user, uint64_t frame, const sulfur_audio_buffer_view *destination,
                                   size_t *frames_generated)
{
    ramp_generator *ramp = user;
    ramp->calls++;
    if (ramp->result != SULFUR_STATUS_SUCCESS) {
        return ramp->result;
    }
    float *samples = destination->planes[0];
    size_t frames = 0U;
    while (frames < destination->frames && frame + frames < ramp->length) {
        samples[frames] = (float)(frame + frames) / 1024.0f;
        frames++;
    }
    *frames_generated = frames;
    return SULFUR_STATUS_SUCCESS;
}

static void test_procedural_offline_playback(void **state)
{
    (void)state;
    sulfur_audio_format format = mono_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED);
    ramp_generator ramp = {.length = 700U};
    sulfur_audio_source *source = NULL;
    assert_int_equal(sulfur_audio_source_create_generator(&format, generate_ramp, &ramp, &source),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_source_set_looping(source, true), SULFUR_STATUS_UNSUPPORTED);

    sulfur_audio_context *context = NULL;
    assert_int_equal(sulfur_audio_context_create(&context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_backend_initialize(context, sulfur_audio_offline_backend()), SULFUR_STATUS_SUCCESS);
    sulfur_audio_playback_description desc = {.format = mono_format(SULFUR_AUDIO_SAMPLE_S32, SULFUR_AUDIO_INTERLEAVED),
                                       .queue_frames = 512U};
    sulfur_audio_stream *stream = NULL;
    assert_int_equal(sulfur_audio_playback_create(context, &desc, &stream), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_stream_start(stream), SULFUR_STATUS_SUCCESS);

    double block[300];
    double rendered[300];
    sulfur_audio_buffer_view block_view = {.format = mono_format(SULFUR_AUDIO_SAMPLE_F64, SULFUR_AUDIO_INTERLEAVED),
                                           .planes = {block}, .frames = 300U};
    sulfur_audio_buffer_view rendered_view = block_view;
    rendered_view.planes[0] = rendered;
    uint64_t frame = 0U;
    for (int pass = 0; pass < 3; pass++) {
        size_t frames = 0U;
        size_t written = 0U;
        assert_int_equal(sulfur_audio_source_read(source, &block_view, &frames), SULFUR_STATUS_SUCCESS);
        assert_int_equal(frames, pass < 2 ? 300U : 100U);
        block_view.frames = frames;
        assert_int_equal(sulfur_audio_stream_write(stream, &block_view, &written), SULFUR_STATUS_SUCCESS);
        assert_int_equal(written, frames);
        block_view.frames = 300U;
        assert_int_equal(sulfur_audio_offline_render(stream, &rendered_view), SULFUR_STATUS_SUCCESS);
        for (size_t index = 0U; index < 300U; index++, frame++) {
            double expected = frame < 700U ? (double)frame / 1024.0 : 0.0;
            assert_float_equal(rendered[index], expected, 1e-9);
        }
    }
    sulfur_audio_context_destroy(context);

    assert_int_equal(sulfur_audio_source_seek(source, 10U), SULFUR_STATUS_SUCCESS);
    float single = 0.0f;
    sulfur_audio_buffer_view single_view = {.format = format, .planes = {&single}, .frames = 1U};
    size_t frames = 0U;
    assert_int_equal(sulfur_audio_source_read(source, &single_view, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 1U);
    assert_float_equal(single, 10.0f / 1024.0f, 0.0f);
    ramp.result = SULFUR_STATUS_TRANSFER_FAILED;
    assert_int_equal(sulfur_audio_source_read(source, &single_view, &frames), SULFUR_STATUS_TRANSFER_FAILED);
    assert_int_equal(frames, 0U);
    sulfur_audio_source_destroy(source);

    format.channel_count = 0U;
    assert_int_equal(sulfur_audio_source_create_generator(&format, generate_ramp, &ramp, &source),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(source);
    format.channel_count = 1U;
    assert_int_equal(sulfur_audio_source_create_generator(&format, NULL, &ramp, &source),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_source_create_generator(NULL, generate_ramp, &ramp, &source),
                     SULFUR_STATUS_INVALID_ARGUMENT);
}

#ifdef __linux__
static void test_playback_allocation_failure(void **state)
{
    (void)state;
    test_backend_probe probe = {.connect_result = SULFUR_STATUS_SUCCESS};
    sulfur_audio_backend backend;
    sulfur_audio_context *context = playback_context(&probe, &backend);
    sulfur_audio_playback_description desc = {
        .format = stereo_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED),
        .queue_frames = 8U,
    };
    sulfur_audio_stream *stream = NULL;
    failing_calloc = true;
    assert_int_equal(sulfur_audio_playback_create(context, &desc, &stream), SULFUR_STATUS_ALLOCATION_FAILED);
    assert_null(stream);
    assert_int_equal(probe.open_calls, 0U);
    sulfur_audio_context_destroy(context);
    assert_int_equal(probe.live_allocations, 0U);
}

static void test_device_allocation_failure(void **state)
{
    (void)state;
    test_backend_probe probe = {.connect_result = SULFUR_STATUS_SUCCESS, .devices = test_devices,
                                .device_count = 3U};
    sulfur_audio_backend backend = test_backend(&probe);
    sulfur_audio_context *context = NULL;
    assert_int_equal(sulfur_audio_context_create(&context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_backend_initialize(context, &backend), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_device_refresh(context), SULFUR_STATUS_SUCCESS);

    unsigned failures = 0U;
    for (unsigned allocation = 0U;; allocation++) {
        remaining_allocations = allocation;
        failing_allocation = true;
        sulfur_status status = sulfur_audio_device_refresh(context);
        bool injected = !failing_allocation;
        failing_allocation = false;
        if (!injected) {
            assert_int_equal(status, SULFUR_STATUS_SUCCESS);
            break;
        }
        assert_int_equal(status, SULFUR_STATUS_ALLOCATION_FAILED);
        assert_test_devices(context);
        failures++;
    }
    assert_true(failures >= 4U);
    assert_test_devices(context);
    sulfur_audio_context_destroy(context);
    assert_int_equal(probe.live_allocations, 0U);

    unsigned event_failures = 0U;
    for (unsigned allocation = 0U;; allocation++) {
        assert_int_equal(sulfur_audio_context_create(&context), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_audio_backend_initialize(context, &backend), SULFUR_STATUS_SUCCESS);
        remaining_allocations = allocation;
        failing_allocation = true;
        sulfur_status status = sulfur_audio_device_refresh(context);
        bool injected = !failing_allocation;
        failing_allocation = false;
        size_t count = 99U;
        assert_int_equal(sulfur_audio_device_count(context, &count), SULFUR_STATUS_SUCCESS);
        if (!injected) {
            assert_int_equal(status, SULFUR_STATUS_SUCCESS);
            assert_int_equal(count, 3U);
            sulfur_audio_context_destroy(context);
            break;
        }
        assert_int_equal(status, SULFUR_STATUS_ALLOCATION_FAILED);
        assert_int_equal(count, 0U);
        expect_device_event(context, SULFUR_AUDIO_DEVICE_ADDED, 41U, SULFUR_AUDIO_DEVICE_PLAYBACK);
        event_failures++;
        sulfur_audio_context_destroy(context);
    }
    assert_true(event_failures > failures);
    assert_int_equal(probe.live_allocations, 0U);
}

static void test_context_allocation_failure(void **state)
{
    (void)state;
    sulfur_audio_context *existing = NULL;
    assert_int_equal(sulfur_audio_context_create(&existing), SULFUR_STATUS_SUCCESS);
    sulfur_audio_context *context = existing;
    failing_calloc = true;
    assert_int_equal(sulfur_audio_context_create(&context), SULFUR_STATUS_ALLOCATION_FAILED);
    assert_null(context);
    assert_false(failing_calloc);
    assert_null(sulfur_audio_context_backend(existing));
    sulfur_audio_context_destroy(existing);
    assert_int_equal(sulfur_audio_context_create(&context), SULFUR_STATUS_SUCCESS);
    sulfur_audio_context_destroy(context);
}
#endif

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_context_create_destroy),
        cmocka_unit_test(test_invalid_arguments),
        cmocka_unit_test(test_backend_lifecycle),
        cmocka_unit_test(test_backend_initialization_failure),
        cmocka_unit_test(test_partial_initialization_cleanup),
        cmocka_unit_test(test_destruction_releases_backend),
        cmocka_unit_test(test_context_without_backend),
        cmocka_unit_test(test_independent_contexts),
        cmocka_unit_test(test_shared_backend_descriptor),
        cmocka_unit_test(test_device_discovery),
        cmocka_unit_test(test_failed_refresh_keeps_snapshot),
        cmocka_unit_test(test_independent_device_snapshots),
        cmocka_unit_test(test_playback_arguments),
        cmocka_unit_test(test_playback_unsupported),
        cmocka_unit_test(test_playback_queue),
        cmocka_unit_test(test_playback_lifecycle),
        cmocka_unit_test(test_stream_clock),
        cmocka_unit_test(test_scheduled_write),
        cmocka_unit_test(test_offline_render),
        cmocka_unit_test(test_offline_render_requires_offline_stream),
        cmocka_unit_test(test_capture_queue),
        cmocka_unit_test(test_device_events),
        cmocka_unit_test(test_offline_capture),
        cmocka_unit_test(test_resource_sharing),
        cmocka_unit_test(test_resource_source_looping),
        cmocka_unit_test(test_procedural_offline_playback),
#ifdef __linux__
        cmocka_unit_test(test_playback_allocation_failure),
        cmocka_unit_test(test_device_allocation_failure),
        cmocka_unit_test(test_context_allocation_failure),
#endif
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
