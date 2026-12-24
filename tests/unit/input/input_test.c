#define _POSIX_C_SOURCE 200809L

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include "input/input_internal.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

typedef struct observations {
    sulfur_input_event_kind kinds[16];
    uint64_t device_ids[16];
    uint64_t lost_count;
    char text[32];
    char native_first;
    size_t count;
    size_t lower_priority_calls;
    uint64_t window_id;
    uint32_t modifiers;
} observations;

static uint64_t fake_clock(void *user)
{
    return *(uint64_t *)user;
}

static sulfur_event_flow high_handler(const void *payload, void *user)
{
    observations *observed = user;
    const sulfur_input_event *event = payload;
    observed->kinds[observed->count] = event->kind;
    observed->device_ids[observed->count++] = event->device_id;
    observed->window_id = event->window_id;
    observed->modifiers = event->modifiers;
    if (event->kind == SULFUR_INPUT_EVENTS_LOST) {
        observed->lost_count += event->lost_count;
    }
    if (event->text != NULL) {
        (void)snprintf(observed->text, sizeof(observed->text), "%s", event->text);
    }
    if (event->native_size != 0U) {
        observed->native_first = ((const char *)event->native_data)[0];
    }
    return event->kind == SULFUR_INPUT_KEY_PRESSED
        ? SULFUR_EVENT_STOP : SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow low_handler(const void *payload, void *user)
{
    (void)payload;
    ++((observations *)user)->lower_priority_calls;
    return SULFUR_EVENT_CONTINUE;
}

static void test_state_and_ownership(void **state)
{
    (void)state;
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_create(events, NULL, &loop), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_event_loop_is_owner_thread(loop));
    assert_int_equal(sulfur_input_context_create(&input), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_backend_initialize(input, SULFUR_INPUT_BACKEND_APPLICATION),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_attach_event_loop(input, loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_attach_event_loop(input, loop), SULFUR_STATUS_RESOURCE_BUSY);
    observations observed = {0};
    sulfur_event_subscription high = 0U;
    sulfur_event_subscription low = 0U;
    assert_int_equal(sulfur_event_on(events, &sulfur_input_event_type, 10,
                                    high_handler, &observed, &high), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_on(events, &sulfur_input_event_type, 0,
                                    low_handler, &observed, &low), SULFUR_STATUS_SUCCESS);
    sulfur_input_control controls[70] = {0};
    controls[0] = (sulfur_input_control){.kind = SULFUR_INPUT_CONTROL_KEY, .native_code = 500U};
    controls[69] = (sulfur_input_control){.kind = SULFUR_INPUT_CONTROL_NATIVE,
                                           .native_type = 99U, .native_code = 200U};
    sulfur_input_device_information description = {
        .backend = SULFUR_INPUT_BACKEND_APPLICATION,
        .name = "Test device",
        .virtual_device = true,
    };
    sulfur_input_device_id id = 0U;
    assert_int_equal(sulfur_input_device_register(input, &description, controls, 70U, &id),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_dispatch(loop, 0U, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.kinds[0], SULFUR_INPUT_DEVICE_CONNECTED);
    sulfur_input_device_information current = {0};
    assert_int_equal(sulfur_input_device_get(input, id, &current), SULFUR_STATUS_SUCCESS);
    assert_int_equal(current.control_count, 70U);
    assert_string_equal(current.name, "Test device");
    sulfur_input_control unknown = {0};
    assert_int_equal(sulfur_input_control_get(input, id, 69U, &unknown), SULFUR_STATUS_SUCCESS);
    assert_int_equal(unknown.native_code, 200U);
    double value = 0.0;
    assert_int_equal(sulfur_input_state_get(input, id, 0U, &value), SULFUR_STATUS_RESOURCE_BUSY);
    bool focused = false;
    assert_int_equal(sulfur_input_focus_get(input, id, &focused), SULFUR_STATUS_RESOURCE_BUSY);
    sulfur_input_event key = {
        .kind = SULFUR_INPUT_KEY_PRESSED,
        .device_id = id,
        .control_index = 0U,
        .value = 1.0,
    };
    assert_int_equal(sulfur_input_publish(input, &key), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_state_get(input, id, 0U, &value), SULFUR_STATUS_SUCCESS);
    assert_true(value == 1.0);
    char text[] = "hello";
    sulfur_input_event message = {
        .kind = SULFUR_INPUT_TEXT_COMMITTED,
        .device_id = id,
        .text = text,
    };
    assert_int_equal(sulfur_input_publish(input, &message), SULFUR_STATUS_SUCCESS);
    (void)strcpy(text, "gone");
    char native[] = "raw";
    sulfur_input_event unknown_event = {
        .kind = SULFUR_INPUT_NATIVE,
        .device_id = id,
        .control_index = 69U,
        .native_data = native,
        .native_size = sizeof(native),
    };
    assert_int_equal(sulfur_input_publish(input, &unknown_event), SULFUR_STATUS_SUCCESS);
    native[0] = 'x';
    assert_int_equal(sulfur_event_loop_dispatch(loop, 0U, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.kinds[1], SULFUR_INPUT_KEY_PRESSED);
    assert_string_equal(observed.text, "hello");
    assert_int_equal(observed.native_first, 'r');
    assert_int_equal(observed.lower_priority_calls, 3U);
    sulfur_input_event contact = {
        .kind = SULFUR_INPUT_CONTACT_BEGAN,
        .device_id = id,
        .contact_id = 123U,
        .x = 12.5,
        .y = 19.0,
    };
    assert_int_equal(sulfur_input_publish(input, &contact), SULFUR_STATUS_SUCCESS);
    size_t contact_count = 0U;
    assert_int_equal(sulfur_input_contact_count(input, id, &contact_count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(contact_count, 1U);
    sulfur_input_contact active = {0};
    assert_int_equal(sulfur_input_contact_at(input, id, 0U, &active), SULFUR_STATUS_SUCCESS);
    assert_int_equal(active.id, 123U);
    sulfur_input_event focus = {.kind = SULFUR_INPUT_FOCUS_CHANGED,
                                .device_id = id, .focused = false};
    assert_int_equal(sulfur_input_publish(input, &focus), SULFUR_STATUS_SUCCESS);
    focused = true;
    assert_int_equal(sulfur_input_focus_get(input, id, &focused), SULFUR_STATUS_SUCCESS);
    assert_false(focused);
    assert_int_equal(sulfur_input_contact_count(input, id, &contact_count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(contact_count, 0U);
    assert_int_equal(sulfur_input_state_get(input, id, 0U, &value), SULFUR_STATUS_SUCCESS);
    assert_true(value == 0.0);
    assert_int_equal(sulfur_input_device_remove(input, id), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_state_get(input, id, 0U, &value), SULFUR_STATUS_INVALID_RANGE);
    sulfur_input_device_id next = 0U;
    assert_int_equal(sulfur_input_device_register(input, &description, controls, 70U, &next),
                     SULFUR_STATUS_SUCCESS);
    assert_true(next != id);
    assert_int_equal(sulfur_input_detach_event_loop(input), SULFUR_STATUS_SUCCESS);
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
}

static void test_queue_recovery(void **state)
{
    (void)state;
    sulfur_event_configuration config = {.queue_capacity = 3U};
    uint64_t now = 100U;
    sulfur_event_loop_configuration loop_config = {.clock = fake_clock, .clock_user = &now};
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    assert_int_equal(sulfur_event_context_create(&config, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_create(events, &loop_config, &loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_context_create(&input), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_backend_initialize(input, SULFUR_INPUT_BACKEND_APPLICATION),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_attach_event_loop(input, loop), SULFUR_STATUS_SUCCESS);
    observations observed = {0};
    sulfur_event_subscription subscription = 0U;
    assert_int_equal(sulfur_event_on(events, &sulfur_input_event_type, 0,
                                    high_handler, &observed, &subscription), SULFUR_STATUS_SUCCESS);
    sulfur_input_control control = {.kind = SULFUR_INPUT_CONTROL_BUTTON};
    sulfur_input_device_information info = {.backend = SULFUR_INPUT_BACKEND_APPLICATION};
    sulfur_input_device_id id = 0U;
    assert_int_equal(sulfur_input_device_register(input, &info, &control, 1U, &id),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_dispatch(loop, 0U, NULL), SULFUR_STATUS_SUCCESS);
    sulfur_input_event press = {
        .kind = SULFUR_INPUT_BUTTON_PRESSED, .device_id = id,
        .control_index = 0U, .value = 1.0,
    };
    for (size_t i = 0U; i < 4U; ++i) {
        assert_int_equal(sulfur_input_publish(input, &press), SULFUR_STATUS_SUCCESS);
    }
    sulfur_input_diagnostics diagnostics = {0};
    assert_int_equal(sulfur_input_get_diagnostics(input, &diagnostics), SULFUR_STATUS_SUCCESS);
    assert_int_equal(diagnostics.dropped_events, 1U);
    assert_int_equal(diagnostics.unsynchronized_devices, 1U);
    assert_int_equal(sulfur_event_loop_dispatch(loop, 0U, NULL), SULFUR_STATUS_SUCCESS);
    now += 1000000U;
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_dispatch(loop, 0U, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.lost_count, 1U);
    assert_int_equal(observed.kinds[4], SULFUR_INPUT_EVENTS_LOST);
    assert_int_equal(observed.kinds[5], SULFUR_INPUT_STATE_SYNCHRONIZED);
    assert_int_equal(sulfur_input_get_diagnostics(input, &diagnostics), SULFUR_STATUS_SUCCESS);
    assert_int_equal(diagnostics.unsynchronized_devices, 0U);
    assert_int_equal(diagnostics.synchronization_events, 1U);
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
}

typedef struct thread_query {
    sulfur_input_context *input;
    sulfur_event_loop *loop;
    sulfur_status status;
    sulfur_status attach_status;
    bool loop_owner;
} thread_query;

static void *query_from_thread(void *user)
{
    thread_query *query = user;
    size_t count = 0U;
    query->status = sulfur_input_device_count(query->input, &count);
    query->loop_owner = sulfur_event_loop_is_owner_thread(query->loop);
    query->attach_status = sulfur_input_attach_event_loop(query->input, query->loop);
    return NULL;
}

static void *attach_foreign_loop(void *user)
{
    thread_query *query = user;
    sulfur_input_context *input = NULL;
    query->status = sulfur_input_context_create(&input);
    if (query->status == SULFUR_STATUS_SUCCESS) {
        query->attach_status = sulfur_input_attach_event_loop(input, query->loop);
    }
    sulfur_input_context_destroy(input);
    return NULL;
}

static void test_owner_thread(void **state)
{
    (void)state;
    sulfur_input_context *input = NULL;
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_create(events, NULL, &loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_context_create(&input), SULFUR_STATUS_SUCCESS);
    thread_query query = {.input = input, .loop = loop};
    pthread_t thread;
    assert_int_equal(pthread_create(&thread, NULL, query_from_thread, &query), 0);
    assert_int_equal(pthread_join(thread, NULL), 0);
    assert_int_equal(query.status, SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(query.attach_status, SULFUR_STATUS_INVALID_ARGUMENT);
    assert_false(query.loop_owner);
    assert_int_equal(pthread_create(&thread, NULL, attach_foreign_loop, &query), 0);
    assert_int_equal(pthread_join(thread, NULL), 0);
    assert_int_equal(query.status, SULFUR_STATUS_SUCCESS);
    assert_int_equal(query.attach_status, SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
}

static void test_pending_retry_cancellation(void **state)
{
    (void)state;
    sulfur_event_configuration config = {.queue_capacity = 1U};
    uint64_t now = 100U;
    sulfur_event_loop_configuration loop_config = {.clock = fake_clock, .clock_user = &now};
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    assert_int_equal(sulfur_event_context_create(&config, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_create(events, &loop_config, &loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_context_create(&input), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_backend_initialize(input, SULFUR_INPUT_BACKEND_APPLICATION),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_attach_event_loop(input, loop), SULFUR_STATUS_SUCCESS);
    sulfur_input_control control = {.kind = SULFUR_INPUT_CONTROL_BUTTON};
    sulfur_input_device_information info = {.backend = SULFUR_INPUT_BACKEND_APPLICATION};
    sulfur_input_device_id id = 0U;
    assert_int_equal(sulfur_input_device_register(input, &info, &control, 1U, &id),
                     SULFUR_STATUS_SUCCESS);
    sulfur_input_event pressed = {
        .kind = SULFUR_INPUT_BUTTON_PRESSED, .device_id = id, .control_index = 0U,
    };
    assert_int_equal(sulfur_input_publish(input, &pressed), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_dispatch(loop, 0U, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_publish(input, &pressed), SULFUR_STATUS_SUCCESS);
    sulfur_input_context_destroy(input);
    now += 1000000U;
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
}

static void test_disconnection_after_loss(void **state)
{
    (void)state;
    sulfur_event_configuration config = {.queue_capacity = 1U};
    uint64_t now = 100U;
    sulfur_event_loop_configuration loop_config = {.clock = fake_clock, .clock_user = &now};
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    assert_int_equal(sulfur_event_context_create(&config, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_create(events, &loop_config, &loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_context_create(&input), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_backend_initialize(input, SULFUR_INPUT_BACKEND_APPLICATION),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_attach_event_loop(input, loop), SULFUR_STATUS_SUCCESS);
    observations observed = {0};
    sulfur_event_subscription subscription = 0U;
    assert_int_equal(sulfur_event_on(events, &sulfur_input_event_type, 0,
                                    high_handler, &observed, &subscription), SULFUR_STATUS_SUCCESS);
    sulfur_input_control control = {.kind = SULFUR_INPUT_CONTROL_BUTTON};
    sulfur_input_device_information info = {.backend = SULFUR_INPUT_BACKEND_APPLICATION};
    sulfur_input_device_id id = 0U;
    assert_int_equal(sulfur_input_device_register(input, &info, &control, 1U, &id),
                     SULFUR_STATUS_SUCCESS);
    sulfur_input_event pressed = {.kind = SULFUR_INPUT_BUTTON_PRESSED, .device_id = id};
    assert_int_equal(sulfur_input_publish(input, &pressed), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_device_remove(input, id), SULFUR_STATUS_SUCCESS);
    size_t count = 1U;
    assert_int_equal(sulfur_input_device_count(input, &count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 0U);
    assert_int_equal(sulfur_event_loop_dispatch(loop, 0U, NULL), SULFUR_STATUS_SUCCESS);
    for (size_t i = 0U; i < 3U; ++i) {
        now += 128000000U;
        assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_event_loop_dispatch(loop, 0U, NULL), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(observed.count, 4U);
    assert_int_equal(observed.kinds[0], SULFUR_INPUT_DEVICE_CONNECTED);
    assert_int_equal(observed.kinds[1], SULFUR_INPUT_EVENTS_LOST);
    assert_int_equal(observed.kinds[2], SULFUR_INPUT_DEVICE_DISCONNECTED);
    assert_int_equal(observed.kinds[3], SULFUR_INPUT_STATE_SYNCHRONIZED);
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
}

static void test_wayland_events(void **state)
{
    (void)state;
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_create(events, NULL, &loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_context_create(&input), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_backend_initialize(input, SULFUR_INPUT_BACKEND_WAYLAND),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_attach_event_loop(input, loop), SULFUR_STATUS_SUCCESS);
    const sulfur_input_device_information info = {
        .backend = SULFUR_INPUT_BACKEND_WAYLAND,
        .classification = SULFUR_INPUT_CLASS_POINTER,
        .logical_source = true,
    };
    observations observed = {0};
    sulfur_event_subscription subscription = 0U;
    assert_int_equal(sulfur_event_on(events, &sulfur_input_event_type, 0,
        high_handler, &observed, &subscription), SULFUR_STATUS_SUCCESS);
    sulfur_input_device_id id = 0U;
    assert_int_equal(sulfur_input_device_register(input, &info, NULL, 0U, &id),
                     SULFUR_STATUS_SUCCESS);
    sulfur_input_event event = {
        .kind = SULFUR_INPUT_POINTER_ENTERED, .device_id = id, .window_id = 42U,
        .modifiers = SULFUR_INPUT_MOD_SHIFT | SULFUR_INPUT_MOD_CONTROL,
    };
    assert_int_equal(sulfur_input_publish(input, &event), SULFUR_STATUS_SUCCESS);
    event.kind = SULFUR_INPUT_POINTER_LEFT;
    assert_int_equal(sulfur_input_publish(input, &event), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_dispatch(loop, 0U, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.count, 3U);
    assert_int_equal(observed.kinds[0], SULFUR_INPUT_DEVICE_CONNECTED);
    assert_int_equal(observed.kinds[1], SULFUR_INPUT_POINTER_ENTERED);
    assert_int_equal(observed.kinds[2], SULFUR_INPUT_POINTER_LEFT);
    assert_int_equal(observed.device_ids[2], id);
    assert_int_equal(observed.window_id, 42U);
    assert_int_equal(observed.modifiers, event.modifiers);
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
}

static void test_text_and_clipboard_application_backend(void **state)
{
    (void)state;
    sulfur_event_context *events = NULL;
    sulfur_input_context *input = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_context_create(&input), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_backend_initialize(input, SULFUR_INPUT_BACKEND_APPLICATION), SULFUR_STATUS_SUCCESS);

    sulfur_input_text_configuration text = {
        .purpose = SULFUR_INPUT_TEXT_PURPOSE_SEARCH,
        .allow_surrounding_text = true,
        .surrounding_text = "héllo",
        .caret_offset = 0U,
        .selection_anchor_offset = 0U,
    };
    sulfur_input_text_session_id first = 0U;
    assert_int_equal(sulfur_input_text_session_start(input, 10U, &text, &first), SULFUR_STATUS_SUCCESS);
    bool available = false;
    assert_int_equal(sulfur_input_text_session_available(input, 10U, &available), SULFUR_STATUS_SUCCESS);
    assert_true(available);

    sulfur_input_text_session_id second = 0U;
    text.purpose = SULFUR_INPUT_TEXT_PURPOSE_NUMBER;
    assert_int_equal(sulfur_input_text_session_start(input, 10U, &text, &second), SULFUR_STATUS_SUCCESS);
    assert_true(second != first);
    assert_int_equal(sulfur_input_text_inject(input, 10U, second, 0U,
        SULFUR_INPUT_TEXT_COMMITTED, "東京", 0U, 0U, 0U, 0U, 0U, true), SULFUR_STATUS_SUCCESS);

    sulfur_input_text_configuration invalid_offset = text;
    invalid_offset.surrounding_text = "é";
    invalid_offset.caret_offset = 1U;
    invalid_offset.selection_anchor_offset = 1U;
    assert_int_equal(sulfur_input_text_session_update(input, second, &invalid_offset),
                     SULFUR_STATUS_INVALID_ARGUMENT);

    const char plain[] = "clipboard text";
    sulfur_input_clipboard_data formats[] = {
        {.mime_type = "text/plain;charset=utf-8", .data = plain, .size = sizeof(plain) - 1U},
        {.mime_type = "text/plain", .data = plain, .size = sizeof(plain) - 1U},
    };
    assert_int_equal(sulfur_input_clipboard_offer(input, 10U, formats, 2U, NULL, NULL, 0U),
                     SULFUR_STATUS_SUCCESS);
    bool clipboard_available = false;
    const char *mimes[4] = {0};
    size_t mime_count = 0U;
    assert_int_equal(sulfur_input_clipboard_query(input, 10U, &clipboard_available,
                     mimes, 4U, &mime_count), SULFUR_STATUS_SUCCESS);
    assert_true(clipboard_available);
    assert_int_equal(mime_count, 2U);

    sulfur_input_clipboard_request_id request = 0U;
    assert_int_equal(sulfur_input_clipboard_request(input, 10U,
                     "text/plain;charset=utf-8", &request), SULFUR_STATUS_SUCCESS);
    sulfur_input_clipboard_status status = SULFUR_INPUT_CLIPBOARD_IDLE;
    assert_int_equal(sulfur_input_clipboard_get_status(input, request, &status), SULFUR_STATUS_SUCCESS);
    assert_int_equal(status, SULFUR_INPUT_CLIPBOARD_COMPLETE);

    assert_int_equal(sulfur_input_clipboard_clear(input, 10U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_text_session_stop(input, second), SULFUR_STATUS_SUCCESS);
    sulfur_input_context_destroy(input);
    sulfur_event_context_destroy(events);
}

typedef struct clipboard_double {
    sulfur_status offer_status;
    unsigned offers, clears, cancels;
    sulfur_input_clipboard_request_id request;
} clipboard_double;

static sulfur_status double_offer(void *user, sulfur_input_clipboard_selection *selection)
{
    clipboard_double *clipboard = user;
    assert_int_equal(selection->count, 1U);
    ++clipboard->offers;
    return clipboard->offer_status;
}

static void double_clear(void *user)
{
    ++((clipboard_double *)user)->clears;
}

static sulfur_status double_request(void *user, sulfur_input_clipboard_request_id id, const char *mime)
{
    assert_string_equal(mime, SULFUR_CLIPBOARD_TEXT);
    ((clipboard_double *)user)->request = id;
    return SULFUR_STATUS_SUCCESS;
}

static void double_cancel(void *user, sulfur_input_clipboard_request_id id)
{
    clipboard_double *clipboard = user;
    assert_int_equal(id, clipboard->request);
    ++clipboard->cancels;
}

typedef struct clipboard_log {
    unsigned counts[SULFUR_INPUT_CLIPBOARD_TRANSFER_CANCELLED + 1];
    sulfur_status status;
    char text[32];
} clipboard_log;

static sulfur_event_flow log_clipboard(const void *payload, void *user)
{
    const sulfur_input_clipboard_event *event = payload;
    clipboard_log *log = user;
    ++log->counts[event->kind];
    log->status = event->status;
    if (event->kind == SULFUR_INPUT_CLIPBOARD_DATA_COMPLETE) {
        assert_true(event->size < sizeof(log->text));
        if (event->size != 0U) memcpy(log->text, event->data, event->size);
        log->text[event->size] = '\0';
    }
    return SULFUR_EVENT_CONTINUE;
}

static uint64_t clipboard_clock(void *user)
{
    return *(const uint64_t *)user;
}

static void test_system_clipboard(void **state)
{
    (void)state;
    static const sulfur_input_clipboard_backend backend = {
        .offer = double_offer, .clear = double_clear, .request = double_request, .cancel = double_cancel,
    };
    uint64_t now = 1000U;
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
    const sulfur_event_loop_configuration config = {.clock = clipboard_clock, .clock_user = &now};
    assert_int_equal(sulfur_event_loop_create(events, &config, &loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_context_create(&input), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_attach_event_loop(input, loop), SULFUR_STATUS_SUCCESS);
    clipboard_log log = {0};
    sulfur_event_subscription subscription;
    assert_int_equal(sulfur_event_on(events, &sulfur_input_clipboard_event_type, 0, log_clipboard,
        &log, &subscription), SULFUR_STATUS_SUCCESS);
    clipboard_double clipboard = {0};
    assert_int_equal(sulfur_input_clipboard_attach(input, &backend, &clipboard), SULFUR_STATUS_SUCCESS);

    /* A busy system clipboard leaves the previous state alone. */
    clipboard.offer_status = SULFUR_STATUS_RESOURCE_BUSY;
    assert_int_equal(sulfur_input_clipboard_offer(input, 1U, NULL, 0U, SULFUR_CLIPBOARD_TEXT, "a", 1U),
        SULFUR_STATUS_RESOURCE_BUSY);
    bool available = true;
    size_t count = 0U;
    assert_int_equal(sulfur_input_clipboard_query(input, 1U, &available, NULL, 0U, &count), SULFUR_STATUS_SUCCESS);
    assert_false(available);
    clipboard.offer_status = SULFUR_STATUS_SUCCESS;
    assert_int_equal(sulfur_input_clipboard_offer(input, 1U, NULL, 0U, SULFUR_CLIPBOARD_TEXT, "a", 1U),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(clipboard.offers, 2U);

    /* Another application takes over. */
    const sulfur_input_clipboard_data format = {.mime_type = SULFUR_CLIPBOARD_TEXT};
    sulfur_input_clipboard_selection *selection = sulfur_input_clipboard_selection_create(&format, 1U);
    assert_non_null(selection);
    sulfur_input_clipboard_select(input, selection, false);
    sulfur_input_clipboard_selection_release(selection);
    assert_int_equal(sulfur_event_loop_dispatch(loop, 0U, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(log.counts[SULFUR_INPUT_CLIPBOARD_OWNERSHIP_LOST], 1U);
    assert_int_equal(log.counts[SULFUR_INPUT_CLIPBOARD_AVAILABILITY_CHANGED], 1U);
    assert_int_equal(log.counts[SULFUR_INPUT_CLIPBOARD_SELECTION_CHANGED], 2U);
    assert_int_equal(sulfur_input_clipboard_clear(input, 1U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(clipboard.clears, 0U);

    /* A transfer completes in parts. */
    assert_int_equal(sulfur_input_clipboard_set_limits(input, 8U, 1U, 12U, 500U), SULFUR_STATUS_SUCCESS);
    sulfur_input_clipboard_request_id request = 0U, second = 0U;
    assert_int_equal(sulfur_input_clipboard_request(input, 1U, SULFUR_CLIPBOARD_PLAIN_TEXT, &request),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_input_clipboard_request(input, 1U, SULFUR_CLIPBOARD_TEXT, &request),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_clipboard_request(input, 1U, SULFUR_CLIPBOARD_TEXT, &second),
        SULFUR_STATUS_RESOURCE_BUSY);
    sulfur_input_clipboard_status status = SULFUR_INPUT_CLIPBOARD_IDLE;
    assert_int_equal(sulfur_input_clipboard_get_status(input, request, &status), SULFUR_STATUS_SUCCESS);
    assert_int_equal(status, SULFUR_INPUT_CLIPBOARD_PENDING);
    assert_int_equal(sulfur_input_clipboard_receive(input, request, "h\xC3", 2U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_clipboard_receive(input, request, "\xA9\n!", 3U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_clipboard_receive(input, request, "long", 4U), SULFUR_STATUS_INVALID_RANGE);
    sulfur_input_clipboard_finish(input, request, SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_dispatch(loop, 0U, NULL), SULFUR_STATUS_SUCCESS);
    assert_string_equal(log.text, "h\xC3\xA9\n!");

    /* Invalid UTF-8 fails instead of reaching the application. */
    assert_int_equal(sulfur_input_clipboard_request(input, 1U, SULFUR_CLIPBOARD_TEXT, &request),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_clipboard_receive(input, request, "\xFF", 1U), SULFUR_STATUS_SUCCESS);
    sulfur_input_clipboard_finish(input, request, SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_input_clipboard_get_status(input, request, &status), SULFUR_STATUS_SUCCESS);
    assert_int_equal(status, SULFUR_INPUT_CLIPBOARD_FAILED);

    /* An application that never answers times out. */
    assert_int_equal(sulfur_input_clipboard_request(input, 1U, SULFUR_CLIPBOARD_TEXT, &request),
        SULFUR_STATUS_SUCCESS);
    now += 499U;
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(clipboard.cancels, 0U);
    now += 1U;
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(clipboard.cancels, 1U);
    assert_int_equal(sulfur_event_loop_dispatch(loop, 0U, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(log.counts[SULFUR_INPUT_CLIPBOARD_TRANSFER_FAILED], 2U);
    assert_int_equal(log.status, SULFUR_STATUS_TRANSFER_FAILED);

    /* Detaching the system clipboard cancels what is pending. */
    assert_int_equal(sulfur_input_clipboard_request(input, 1U, SULFUR_CLIPBOARD_TEXT, &request),
        SULFUR_STATUS_SUCCESS);
    sulfur_input_clipboard_detach(input);
    assert_int_equal(clipboard.cancels, 2U);
    assert_int_equal(sulfur_event_loop_dispatch(loop, 0U, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(log.counts[SULFUR_INPUT_CLIPBOARD_TRANSFER_CANCELLED], 1U);
    assert_int_equal(log.counts[SULFUR_INPUT_CLIPBOARD_AVAILABILITY_CHANGED], 2U);
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
}

static void test_bounded_text_edit(void **state)
{
    (void)state;
    char text[7] = "A\xC3\xA9";
    size_t length = 3;
    bool changed = false;
    assert_int_equal(sulfur_input_edit_text(text, sizeof(text), &length, 1, "B\n", &changed), SULFUR_STATUS_SUCCESS);
    assert_true(changed);
    assert_string_equal(text, "AB");
    assert_int_equal(sulfur_input_edit_text(text, sizeof(text), &length, 0, "xy\xE2\x82\xAC", &changed), SULFUR_STATUS_SUCCESS);
    assert_string_equal(text, "ABxy");
    assert_int_equal(sulfur_input_edit_text(text, sizeof(text), &length, 2, text, &changed), SULFUR_STATUS_SUCCESS);
    assert_string_equal(text, "ABABxy");
    assert_int_equal(length, 6);
}

static void test_key_text_capture(void **state)
{
    (void)state;
    sulfur_input_captured_key keys[2] = {0};
    sulfur_input_event event = {.kind=SULFUR_INPUT_KEY_PRESSED,.device_id=7,.control_index=4};
    char text[5];
    bool active;
    assert_false(sulfur_input_key_text_event(keys,2,&event,text,&active));
    assert_true(active);
    event.kind = SULFUR_INPUT_TEXT_COMMITTED;
    event.text = "\xC3\xA9x";
    assert_true(sulfur_input_key_text_event(keys,2,&event,text,&active));
    assert_string_equal(text,"\xC3\xA9");
    event.kind = SULFUR_INPUT_KEY_RELEASED;
    event.device_id = 8;
    assert_false(sulfur_input_key_text_event(keys,2,&event,text,&active));
    assert_true(active);
    event.device_id = 7;
    assert_true(sulfur_input_key_text_event(keys,2,&event,text,&active));
    assert_string_equal(text,"\xC3\xA9");
    assert_false(active);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_state_and_ownership),
        cmocka_unit_test(test_queue_recovery),
        cmocka_unit_test(test_owner_thread),
        cmocka_unit_test(test_pending_retry_cancellation),
        cmocka_unit_test(test_disconnection_after_loss),
        cmocka_unit_test(test_wayland_events),
        cmocka_unit_test(test_text_and_clipboard_application_backend),
        cmocka_unit_test(test_system_clipboard),
        cmocka_unit_test(test_bounded_text_edit), cmocka_unit_test(test_key_text_capture),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
