#define _POSIX_C_SOURCE 200809L

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/event.h>

#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>

typedef struct score_event {
    int value;
} score_event;

static const sulfur_event_type score_type = {.size = sizeof(score_event)};
static const sulfur_event_type other_type = {.size = sizeof(score_event)};

typedef struct handler_state {
    sulfur_event_context *events;
    sulfur_event_subscription remove;
    int order[16];
    size_t count;
    bool nested;
} handler_state;

static sulfur_event_flow high_handler(const void *payload, void *user)
{
    handler_state *state = user;
    const score_event *event = payload;
    state->order[state->count++] = event->value * 10 + 1;
    if (state->remove != 0U) {
        assert_int_equal(sulfur_event_off(state->events, state->remove),
                         SULFUR_STATUS_SUCCESS);
        state->remove = 0U;
    }
    if (state->nested) {
        state->nested = false;
        score_event next = {.value = 2};
        assert_int_equal(sulfur_event_emit(state->events, &score_type, &next),
                         SULFUR_STATUS_SUCCESS);
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow low_handler(const void *payload, void *user)
{
    handler_state *state = user;
    const score_event *event = payload;
    state->order[state->count++] = event->value * 10 + 2;
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow stop_handler(const void *payload, void *user)
{
    handler_state *state = user;
    const score_event *event = payload;
    state->order[state->count++] = event->value * 10 + 3;
    return SULFUR_EVENT_STOP;
}

static void test_registration_dispatch(void **state)
{
    (void)state;
    sulfur_event_context *events = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events),
                     SULFUR_STATUS_SUCCESS);
    handler_state observed = {.events = events};
    sulfur_event_subscription low = 0U;
    sulfur_event_subscription high = 0U;
    sulfur_event_subscription once = 0U;
    assert_int_equal(sulfur_event_on(events, &score_type, 0, low_handler,
        &observed, &low), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_on(events, &score_type, 10, high_handler,
        &observed, &high), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_once(events, &score_type, 5, stop_handler,
        &observed, &once), SULFUR_STATUS_SUCCESS);
    score_event event = {.value = 1};
    assert_int_equal(sulfur_event_emit(events, &score_type, &event),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.count, 2U);
    assert_int_equal(observed.order[0], 11);
    assert_int_equal(observed.order[1], 13);
    assert_int_equal(sulfur_event_emit(events, &score_type, &event),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.order[2], 11);
    assert_int_equal(observed.order[3], 12);
    observed.remove = low;
    observed.nested = true;
    assert_int_equal(sulfur_event_emit(events, &score_type, &event),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.order[4], 11);
    assert_int_equal(observed.order[5], 21);
    assert_int_equal(observed.count, 6U);
    assert_int_equal(sulfur_event_off(events, high), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_off(events, high), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_event_emit(events, &other_type, &event),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.count, 6U);
    sulfur_event_context_destroy(events);
}

static void test_queue_limits(void **state)
{
    (void)state;
    sulfur_event_context *events = NULL;
    sulfur_event_configuration config = {.queue_capacity = 2U, .dispatch_limit = 1U};
    assert_int_equal(sulfur_event_context_create(&config, &events),
                     SULFUR_STATUS_SUCCESS);
    handler_state observed = {0};
    sulfur_event_subscription subscription = 0U;
    assert_int_equal(sulfur_event_on(events, &score_type, 0, low_handler,
        &observed, &subscription), SULFUR_STATUS_SUCCESS);
    score_event first = {.value = 1};
    score_event second = {.value = 2};
    assert_int_equal(sulfur_event_enqueue(events, &score_type, &first),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_enqueue(events, &score_type, &second),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_enqueue(events, &score_type, &second),
                     SULFUR_STATUS_RESOURCE_BUSY);
    size_t pending = 0U;
    size_t capacity = 0U;
    assert_int_equal(sulfur_event_pending(events, &pending, &capacity),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(pending, 2U);
    assert_int_equal(capacity, 2U);
    first.value = 9;
    size_t dispatched = 0U;
    assert_int_equal(sulfur_event_dispatch(events, 0U, &dispatched),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(dispatched, 1U);
    assert_int_equal(observed.order[0], 12);
    assert_int_equal(sulfur_event_dispatch(events, 0U, &dispatched),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.order[1], 22);
    sulfur_event_context_destroy(events);
}

typedef struct loop_state {
    uint64_t now;
    uint32_t fired;
    int source_fd;
} loop_state;

static uint64_t test_clock(void *user)
{
    return ((loop_state *)user)->now;
}

static void timer_callback(void *user)
{
    ++((loop_state *)user)->fired;
}

static sulfur_status source_callback(void *user, uint32_t readiness)
{
    loop_state *state = user;
    assert_true((readiness & SULFUR_EVENT_READABLE) != 0U);
    char byte = 0;
    assert_int_equal(read(state->source_fd, &byte, 1U), 1);
    ++state->fired;
    return SULFUR_STATUS_SUCCESS;
}

static void test_loop_sources_and_timers(void **state)
{
    (void)state;
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    loop_state observed = {.now = 100U};
    sulfur_event_loop_configuration config = {
        .clock = test_clock, .clock_user = &observed,
    };
    assert_int_equal(sulfur_event_context_create(NULL, &events),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_create(events, &config, &loop),
                     SULFUR_STATUS_SUCCESS);
    sulfur_event_timer one = 0U;
    sulfur_event_timer repeated = 0U;
    assert_int_equal(sulfur_event_loop_after(loop, 10U, timer_callback,
        &observed, &one), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_every(loop, 5U, timer_callback,
        &observed, &repeated), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.fired, 0U);
    observed.now = 105U;
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.fired, 1U);
    observed.now = 110U;
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.fired, 3U);
    assert_int_equal(sulfur_event_loop_cancel_timer(loop, repeated),
                     SULFUR_STATUS_SUCCESS);
    observed.now = 200U;
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.fired, 3U);
    int descriptors[2] = {-1, -1};
    assert_int_equal(pipe(descriptors), 0);
    observed.source_fd = descriptors[0];
    sulfur_event_source source = 0U;
    assert_int_equal(sulfur_event_loop_add_source(loop, descriptors[0],
        SULFUR_EVENT_READABLE, NULL, source_callback, NULL, &observed, &source),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(write(descriptors[1], "x", 1U), 1);
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(observed.fired, 4U);
    assert_int_equal(sulfur_event_loop_remove_source(loop, source),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(close(descriptors[0]), 0);
    assert_int_equal(close(descriptors[1]), 0);
    assert_int_equal(sulfur_event_loop_stop(loop), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_event_loop_stopped(loop));
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
}

typedef struct producer_state {
    sulfur_event_context *events;
    score_event event;
} producer_state;

static void *producer(void *user)
{
    producer_state *state = user;
    assert_int_equal(sulfur_event_enqueue(state->events, &score_type,
                     &state->event), SULFUR_STATUS_SUCCESS);
    return NULL;
}

static void test_cross_thread_submission(void **state)
{
    (void)state;
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &events),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_create(events, NULL, &loop),
                     SULFUR_STATUS_SUCCESS);
    handler_state observed = {0};
    sulfur_event_subscription subscription = 0U;
    assert_int_equal(sulfur_event_on(events, &score_type, 0, low_handler,
        &observed, &subscription), SULFUR_STATUS_SUCCESS);
    producer_state submitted = {.events = events, .event = {.value = 4}};
    pthread_t thread;
    assert_int_equal(pthread_create(&thread, NULL, producer, &submitted), 0);
    assert_int_equal(sulfur_event_loop_wait(loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(pthread_join(thread, NULL), 0);
    size_t count = 0U;
    assert_int_equal(sulfur_event_loop_dispatch(loop, 0U, &count),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 1U);
    assert_int_equal(observed.order[0], 42);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
}

typedef struct owned_payload {
    char *text;
} owned_payload;

typedef struct ownership_tracker {
    uint32_t copies;
    uint32_t destroys;
    uint32_t observed;
    bool fail_copy;
} ownership_tracker;

static sulfur_status owned_copy(void *destination, const void *source, void *user)
{
    ownership_tracker *tracker = user;
    const owned_payload *src = source;
    owned_payload *dst = destination;
    if (tracker->fail_copy) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t len = strlen(src->text) + 1U;
    dst->text = malloc(len);
    if (dst->text == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(dst->text, src->text, len);
    ++tracker->copies;
    return SULFUR_STATUS_SUCCESS;
}

static void owned_destroy(void *payload, void *user)
{
    ownership_tracker *tracker = user;
    owned_payload *owned = payload;
    if (owned->text != NULL) {
        free(owned->text);
        owned->text = NULL;
        ++tracker->destroys;
    }
}

static sulfur_event_flow owned_handler(const void *payload, void *user)
{
    ownership_tracker *tracker = user;
    const owned_payload *owned = payload;
    assert_string_equal(owned->text, "hello");
    ++tracker->observed;
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow zero_handler(const void *payload, void *user)
{
    assert_null(payload);
    ++*(uint32_t *)user;
    return SULFUR_EVENT_CONTINUE;
}

static void test_payload_ownership_and_independent_contexts(void **state)
{
    (void)state;
    ownership_tracker tracker = {0};
    const sulfur_event_type owned_type = {
        .size = sizeof(owned_payload),
        .copy = owned_copy,
        .destroy = owned_destroy,
        .user = &tracker,
    };
    const sulfur_event_type ping_type = {.size = 0U};

    sulfur_event_context *first = NULL;
    sulfur_event_context *second = NULL;
    assert_int_equal(sulfur_event_context_create(NULL, &first),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_context_create(NULL, &second),
                     SULFUR_STATUS_SUCCESS);

    sulfur_event_subscription sub1 = 0U;
    sulfur_event_subscription sub2 = 0U;
    uint32_t pings = 0U;
    assert_int_equal(sulfur_event_on(first, &owned_type, 0, owned_handler,
        &tracker, &sub1), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_on(second, &ping_type, 0, zero_handler,
        &pings, &sub2), SULFUR_STATUS_SUCCESS);

    char buffer[] = "hello";
    owned_payload payload = {.text = buffer};
    assert_int_equal(sulfur_event_enqueue(first, &owned_type, &payload),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_enqueue(first, &owned_type, &payload),
                     SULFUR_STATUS_SUCCESS);
    buffer[0] = 'X';

    tracker.fail_copy = true;
    assert_int_equal(sulfur_event_enqueue(first, &owned_type, &payload),
                     SULFUR_STATUS_ALLOCATION_FAILED);
    tracker.fail_copy = false;

    size_t dispatched = 0U;
    assert_int_equal(sulfur_event_dispatch(first, 1U, &dispatched),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(dispatched, 1U);
    assert_int_equal(tracker.observed, 1U);
    assert_int_equal(tracker.copies, 2U);
    assert_int_equal(tracker.destroys, 1U);

    assert_int_equal(sulfur_event_emit(second, &ping_type, NULL),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(pings, 1U);
    assert_int_equal(tracker.observed, 1U);

    sulfur_event_context_destroy(first);
    assert_int_equal(tracker.destroys, 2U);
    sulfur_event_context_destroy(second);
}

typedef struct prepare_state {
    uint32_t prepares;
    uint32_t cancels;
    uint32_t readies;
    int fd;
} prepare_state;

static sulfur_status source_prepare_cb(void *user, uint32_t *interest)
{
    prepare_state *state = user;
    ++state->prepares;
    *interest = SULFUR_EVENT_READABLE;
    return SULFUR_STATUS_SUCCESS;
}

static void source_cancel_cb(void *user)
{
    prepare_state *state = user;
    ++state->cancels;
}

static sulfur_status source_ready_cb(void *user, uint32_t readiness)
{
    prepare_state *state = user;
    (void)readiness;
    char ch = 0;
    assert_int_equal(read(state->fd, &ch, 1U), 1);
    ++state->readies;
    return SULFUR_STATUS_SUCCESS;
}

static uint64_t thread_cpu_ns(void)
{
    struct timespec value = {0};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &value) != 0) {
        return 0U;
    }
    return (uint64_t)value.tv_sec * 1000000000U + (uint64_t)value.tv_nsec;
}

static void test_timer_reschedule_prepare_and_idle_cpu(void **state)
{
    (void)state;
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    loop_state clock_state = {.now = 1000U};
    sulfur_event_loop_configuration config = {
        .clock = test_clock, .clock_user = &clock_state,
    };
    assert_int_equal(sulfur_event_context_create(NULL, &events),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_create(events, &config, &loop),
                     SULFUR_STATUS_SUCCESS);

    sulfur_event_timer timer = 0U;
    assert_int_equal(sulfur_event_loop_after(loop, 50U, timer_callback,
        &clock_state, &timer), SULFUR_STATUS_SUCCESS);
    clock_state.now = 1020U;
    assert_int_equal(sulfur_event_loop_reschedule_timer(loop, timer, 100U),
                     SULFUR_STATUS_SUCCESS);
    clock_state.now = 1060U;
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(clock_state.fired, 0U);
    clock_state.now = 1120U;
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(clock_state.fired, 1U);

    int pipe_fds[2] = {-1, -1};
    assert_int_equal(pipe(pipe_fds), 0);
    prepare_state prep = {.fd = pipe_fds[0]};
    sulfur_event_source source = 0U;
    assert_int_equal(sulfur_event_loop_add_source(loop, pipe_fds[0], 0U,
        source_prepare_cb, source_ready_cb, source_cancel_cb, &prep, &source),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(prep.prepares, 1U);
    assert_int_equal(prep.cancels, 1U);
    assert_int_equal(prep.readies, 0U);

    assert_int_equal(write(pipe_fds[1], "z", 1U), 1);
    assert_int_equal(sulfur_event_loop_poll(loop), SULFUR_STATUS_SUCCESS);
    assert_int_equal(prep.prepares, 2U);
    assert_int_equal(prep.cancels, 1U);
    assert_int_equal(prep.readies, 1U);

    assert_int_equal(sulfur_event_loop_remove_source(loop, source),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(close(pipe_fds[0]), 0);
    assert_int_equal(close(pipe_fds[1]), 0);
    sulfur_event_loop_destroy(loop);

    assert_int_equal(sulfur_event_loop_create(events, NULL, &loop),
                     SULFUR_STATUS_SUCCESS);
    uint64_t cpu_before = thread_cpu_ns();
    assert_int_equal(sulfur_event_loop_wait_timeout(loop, 15000000U),
                     SULFUR_STATUS_SUCCESS);
    uint64_t cpu_used = thread_cpu_ns() - cpu_before;
    assert_true(cpu_used < 5000000U);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
}

struct connected_test {
    sulfur_event_context *context;
    sulfur_event_endpoint output, remove;
    unsigned calls;
    double timestamp;
    int value;
};

static sulfur_status receive_connected(const sulfur_event_delivery *event,void *owner)
{
    struct connected_test *state = owner;
    ++state->calls;
    state->timestamp = event->timestamp;
    state->value = *(const int *)event->payload;
    if (state->remove != 0) {
        const sulfur_status status = sulfur_event_endpoint_remove(state->context,state->remove);
        state->remove = 0;
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    return state->output == 0 ? SULFUR_STATUS_SUCCESS :
        sulfur_event_publish(state->context,state->output,event->timestamp+10,event->payload);
}

static void test_connected_events(void **user)
{
    (void)user;
    static const sulfur_event_type integer = {.size = sizeof(int)}, different = {.size = sizeof(int)};
    sulfur_event_context *context;
    const sulfur_event_configuration config = {.once_per_timestamp = true,.endpoint_limit = 6,.connection_limit = 4};
    assert_int_equal(sulfur_event_context_create(&config,&context),SULFUR_STATUS_SUCCESS);
    struct connected_test nodes[] = {{.context=context},{.context=context},{.context=context}};
    sulfur_event_endpoint inputs[3];
    for (unsigned i = 0; i < 3; ++i) {
        assert_int_equal(sulfur_event_endpoint_add(context,
            &(const sulfur_event_endpoint_description){i == 2 ? &different : &integer,SULFUR_EVENT_INPUT,receive_connected,&nodes[i]},
            &inputs[i]),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_event_endpoint_add(context,
            &(const sulfur_event_endpoint_description){&integer,SULFUR_EVENT_OUTPUT,NULL,&nodes[i]},&nodes[i].output),
            SULFUR_STATUS_SUCCESS);
    }
    sulfur_event_connection forward, backward, fan, duplicate;
    assert_int_equal(sulfur_event_connect(context,nodes[0].output,inputs[2],&forward),SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_event_connect(context,nodes[0].output,inputs[1],&forward),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_connect(context,nodes[1].output,inputs[0],&backward),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_connect(context,nodes[0].output,inputs[0],&fan),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_connect(context,nodes[0].output,inputs[1],&duplicate),SULFUR_STATUS_SUCCESS);
    assert_int_equal(duplicate,forward);
    sulfur_event_connection_information info;
    assert_int_equal(sulfur_event_get_connection(context,fan,&info),SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.destination,inputs[0]);
    for (unsigned i = 0; i < 2; ++i) {
        const double timestamp = 7.5+i;
        assert_int_equal(sulfur_event_publish(context,nodes[0].output,timestamp,&(int){17}),SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_event_publish(context,nodes[0].output,timestamp,&(int){99}),SULFUR_STATUS_SUCCESS);
        for (unsigned j = 0; j < 5; ++j) {
            assert_int_equal(sulfur_event_dispatch(context,0,NULL),SULFUR_STATUS_SUCCESS);
        }
        assert_int_equal(nodes[0].calls,2*(i+1));
        assert_int_equal(nodes[1].calls,i+1);
        assert_float_equal(nodes[0].timestamp,timestamp,0);
        assert_float_equal(nodes[1].timestamp,timestamp,0);
        assert_int_equal(nodes[0].value,17);
    }
    nodes[1].remove = inputs[0];
    assert_int_equal(sulfur_event_publish(context,nodes[0].output,9.5,&(int){1}),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_dispatch(context,0,NULL),SULFUR_STATUS_SUCCESS);
    assert_int_equal(nodes[0].calls,4);
    assert_int_equal(nodes[1].calls,3);
    assert_int_equal(sulfur_event_get_connection(context,backward,&info),SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_event_disconnect(context,forward),SULFUR_STATUS_SUCCESS);
    sulfur_event_context_destroy(context);
}

struct resume_connected {
    sulfur_event_context *context;
    sulfur_event_endpoint input;
};

static void resume_connected(void *user)
{
    const struct resume_connected *work = user;
    assert_int_equal(sulfur_event_send(work->context,work->input,99,&(int){21}),SULFUR_STATUS_SUCCESS);
}

static void test_connected_cascade_resumption(void **user)
{
    (void)user;
    static const sulfur_event_type integer = {.size = sizeof(int)};
    const sulfur_event_configuration config = {.once_per_timestamp = true,.ordered_connected = true};
    sulfur_event_context *context = NULL;
    assert_int_equal(sulfur_event_context_create(&config,&context),SULFUR_STATUS_SUCCESS);
    struct connected_test observed = {.context = context};
    sulfur_event_endpoint input;
    assert_int_equal(sulfur_event_endpoint_add(context,
        &(const sulfur_event_endpoint_description){&integer,SULFUR_EVENT_INPUT,receive_connected,&observed},
        &input),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_send(context,input,2,&(int){20}),SULFUR_STATUS_SUCCESS);
    double time;
    size_t count;
    sulfur_event_cascade *first = sulfur_event_capture_pending_cascade(context,&time,&count);
    assert_non_null(first);
    assert_float_equal(time,2,0);
    assert_int_equal(count,1);
    assert_int_equal(sulfur_event_dispatch(context,1,NULL),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_send(context,input,3,&(int){30}),SULFUR_STATUS_SUCCESS);
    struct resume_connected work = {context,input};
    sulfur_event_in_cascade(context,first,resume_connected,&work);
    sulfur_event_release_cascade(context,first);
    assert_int_equal(sulfur_event_dispatch(context,1,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(observed.timestamp,2,0);
    assert_int_equal(observed.value,21);
    assert_int_equal(sulfur_event_dispatch(context,1,NULL),SULFUR_STATUS_SUCCESS);
    assert_float_equal(observed.timestamp,3,0);
    assert_int_equal(observed.value,30);
    sulfur_event_context_destroy(context);
}

static size_t owned_size(const void *payload,void *user)
{
    (void)user;
    return strlen(((const owned_payload *)payload)->text)+1;
}

static sulfur_status receive_owned(const sulfur_event_delivery *delivery,void *owner)
{
    owned_handler(delivery->payload,owner);
    return SULFUR_STATUS_SUCCESS;
}

static void test_connected_limits_and_payload(void **user)
{
    (void)user;
    ownership_tracker tracker = {0};
    const sulfur_event_type type = {.size=sizeof(owned_payload),.copy=owned_copy,.destroy=owned_destroy,
        .user=&tracker,.retained_size=owned_size};
    const sulfur_event_configuration config = {.queue_capacity=2,.cascade_limit=1,.connected_payload_bytes=512,
        .endpoint_limit=3,.connection_limit=2};
    sulfur_event_context *context;
    assert_int_equal(sulfur_event_context_create(&config,&context),SULFUR_STATUS_SUCCESS);
    sulfur_event_endpoint source, a, b, overflow;
    const sulfur_event_endpoint_description input = {&type,SULFUR_EVENT_INPUT,receive_owned,&tracker};
    assert_int_equal(sulfur_event_endpoint_add(context,&(const sulfur_event_endpoint_description){&type,SULFUR_EVENT_OUTPUT,NULL,&tracker},
        &source),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_endpoint_add(context,&input,&a),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_endpoint_add(context,&input,&b),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_endpoint_add(context,&input,&overflow),SULFUR_STATUS_INVALID_RANGE);
    sulfur_event_connection connection;
    assert_int_equal(sulfur_event_connect(context,source,a,&connection),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_connect(context,source,b,&connection),SULFUR_STATUS_SUCCESS);
    char oversized[1024];
    memset(oversized,'x',sizeof(oversized)-1);
    oversized[sizeof(oversized)-1] = 0;
    assert_int_equal(sulfur_event_publish(context,source,1,&(owned_payload){.text=oversized}),SULFUR_STATUS_INVALID_RANGE);
    char bytes[] = "hello";
    assert_int_equal(sulfur_event_publish(context,source,2,&(owned_payload){.text=bytes}),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_publish(context,source,2,&(owned_payload){.text=bytes}),SULFUR_STATUS_RESOURCE_BUSY);
    bytes[0] = 'X';
    assert_int_equal(sulfur_event_dispatch(context,0,NULL),SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(tracker.copies,1);
    assert_int_equal(tracker.destroys,1);
    assert_int_equal(tracker.observed,1);
    bytes[0] = 'h';
    assert_int_equal(sulfur_event_publish(context,source,3,&(owned_payload){.text=bytes}),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_endpoint_remove(context,source),SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_dispatch(context,0,NULL),SULFUR_STATUS_SUCCESS);
    assert_int_equal(tracker.copies,2);
    assert_int_equal(tracker.destroys,2);
    assert_int_equal(tracker.observed,1);
    sulfur_event_context_destroy(context);
}

static void test_ring_buffer_and_batch_drain(void **user)
{
    (void)user;
    const sulfur_event_configuration config = {.queue_capacity = 4U, .dispatch_limit = 2U};
    sulfur_event_context *context = NULL;
    assert_int_equal(sulfur_event_context_create(&config, &context), SULFUR_STATUS_SUCCESS);

    handler_state state = {.events = context};
    sulfur_event_subscription sub = 0U;
    assert_int_equal(sulfur_event_on(context, &score_type, 0, high_handler, &state, &sub),
                     SULFUR_STATUS_SUCCESS);

    for (int round = 0; round < 5; ++round) {
        for (int i = 0; i < 4; ++i) {
            const score_event event = {.value = round * 10 + i};
            assert_int_equal(sulfur_event_enqueue(context, &score_type, &event), SULFUR_STATUS_SUCCESS);
        }
        const score_event extra = {.value = 999};
        assert_int_equal(sulfur_event_enqueue(context, &score_type, &extra), SULFUR_STATUS_RESOURCE_BUSY);

        sulfur_event_batch_entry entries[4];
        alignas(max_align_t) unsigned char payload_buffer[4 * 32];
        size_t drained = 0U;
        size_t bytes = 0U;
        assert_int_equal(sulfur_event_drain(context, entries, 4U, payload_buffer, sizeof(payload_buffer),
                                            &drained, &bytes), SULFUR_STATUS_SUCCESS);
        assert_int_equal(drained, 4U);
        assert_true(bytes >= 4U * sizeof(score_event));
        assert_int_equal(state.count, 0U);
        for (size_t i = 0U; i < drained; ++i) {
            assert_ptr_equal(entries[i].type, &score_type);
            assert_int_equal(entries[i].size, sizeof(score_event));
            assert_int_equal(((const score_event *)entries[i].payload)->value, round * 10 + (int)i);
        }
        sulfur_event_drain_release(entries, drained);
    }

    size_t pending = 99U;
    assert_int_equal(sulfur_event_pending(context, &pending, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(pending, 0U);

    ownership_tracker tracker = {0};
    const sulfur_event_type owned_type = {
        .size = sizeof(owned_payload),
        .copy = owned_copy,
        .destroy = owned_destroy,
        .user = &tracker,
    };
    char first_text[] = "alpha";
    char second_text[] = "beta";
    assert_int_equal(sulfur_event_enqueue(context, &owned_type, &(owned_payload){.text = first_text}),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_enqueue(context, &owned_type, &(owned_payload){.text = second_text}),
                     SULFUR_STATUS_SUCCESS);
    first_text[0] = 'X';

    sulfur_event_batch_entry owned_entries[2];
    alignas(max_align_t) unsigned char tiny[1];
    size_t drained = 0U;
    size_t needed = 0U;
    assert_int_equal(sulfur_event_drain(context, owned_entries, 2U, tiny, sizeof(tiny), &drained, &needed),
                     SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(drained, 0U);
    assert_int_equal(needed, sizeof(owned_payload));

    alignas(max_align_t) unsigned char owned_buffer[2 * 32];
    assert_int_equal(sulfur_event_drain(context, owned_entries, 2U, owned_buffer, sizeof(owned_buffer),
                                        &drained, &needed), SULFUR_STATUS_SUCCESS);
    assert_int_equal(drained, 2U);
    assert_string_equal(((const owned_payload *)owned_entries[0].payload)->text, "alpha");
    assert_string_equal(((const owned_payload *)owned_entries[1].payload)->text, "beta");
    assert_int_equal(tracker.copies, 2U);
    assert_int_equal(tracker.destroys, 0U);
    sulfur_event_drain_release(owned_entries, drained);
    assert_int_equal(tracker.destroys, 2U);

    sulfur_event_endpoint input = 0U;
    assert_int_equal(sulfur_event_endpoint_add(context,
        &(const sulfur_event_endpoint_description){&score_type, SULFUR_EVENT_INPUT, receive_owned, &tracker},
        &input), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_enqueue(context, &score_type, &(score_event){.value = 7}),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_send(context, input, 1.0, &(score_event){.value = 8}),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_event_drain(context, owned_entries, 2U, owned_buffer, sizeof(owned_buffer),
                                        &drained, &needed), SULFUR_STATUS_SUCCESS);
    assert_int_equal(drained, 1U);
    assert_int_equal(((const score_event *)owned_entries[0].payload)->value, 7);
    assert_int_equal(sulfur_event_drain(context, owned_entries, 2U, owned_buffer, sizeof(owned_buffer),
                                        &drained, &needed), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(drained, 0U);

    sulfur_event_context_destroy(context);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_registration_dispatch),
        cmocka_unit_test(test_queue_limits),
        cmocka_unit_test(test_connected_events),
        cmocka_unit_test(test_connected_cascade_resumption),
        cmocka_unit_test(test_connected_limits_and_payload),
        cmocka_unit_test(test_loop_sources_and_timers),
        cmocka_unit_test(test_cross_thread_submission),
        cmocka_unit_test(test_payload_ownership_and_independent_contexts),
        cmocka_unit_test(test_timer_reschedule_prepare_and_idle_cpu),
        cmocka_unit_test(test_ring_buffer_and_batch_drain),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
