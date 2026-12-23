#define _POSIX_C_SOURCE 200809L

#include <sulfur/event.h>
#include <sulfur/runtime.h>

#include <stdio.h>
#include <time.h>

static const sulfur_event_type counter_type = {.size = sizeof(uint64_t)};

static uint64_t now_ns(clockid_t clock)
{
    struct timespec value = {0};
    if (clock_gettime(clock, &value) != 0) {
        return 0U;
    }
    return (uint64_t)value.tv_sec * 1000000000U + (uint64_t)value.tv_nsec;
}

static sulfur_event_flow count_event(const void *payload, void *user)
{
    (void)payload;
    ++*(uint64_t *)user;
    return SULFUR_EVENT_CONTINUE;
}

static void count_timer(void *user)
{
    ++*(uint64_t *)user;
}

static sulfur_status count_hook(sulfur_runtime *runtime,
    const sulfur_runtime_context *context, void *user)
{
    (void)runtime;
    (void)context;
    ++*(uint64_t *)user;
    return SULFUR_STATUS_SUCCESS;
}

int main(void)
{
    const uint64_t iterations = 100000U;
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_runtime *runtime = NULL;
    sulfur_status status = sulfur_event_context_create(
        &(sulfur_event_configuration){.queue_capacity = iterations,
                               .dispatch_limit = iterations}, &events);
    uint64_t observed = 0U;
    sulfur_event_subscription subscription = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(events, &counter_type, 0, count_event,
                                  &observed, &subscription);
    }
    uint64_t payload = 1U;
    uint64_t start = now_ns(CLOCK_MONOTONIC);
    for (uint64_t i = 0U; i < iterations && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_event_emit(events, &counter_type, &payload);
    }
    uint64_t immediate_ns = now_ns(CLOCK_MONOTONIC) - start;
    start = now_ns(CLOCK_MONOTONIC);
    for (uint64_t i = 0U; i < iterations && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_event_enqueue(events, &counter_type, &payload);
    }
    size_t dispatched = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_dispatch(events, iterations, &dispatched);
    }
    uint64_t queued_ns = now_ns(CLOCK_MONOTONIC) - start;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_loop_create(events, NULL, &loop);
    }
    start = now_ns(CLOCK_MONOTONIC);
    for (uint64_t i = 0U; i < iterations && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_event_timer timer = 0U;
        status = sulfur_event_loop_after(loop, 1000000000U,
                                          count_timer, &observed, &timer);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_event_loop_cancel_timer(loop, timer);
        }
    }
    uint64_t timer_ns = now_ns(CLOCK_MONOTONIC) - start;
    uint64_t idle_cpu_start = now_ns(CLOCK_THREAD_CPUTIME_ID);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_loop_wait_timeout(loop, 20000000U);
    }
    uint64_t idle_cpu_ns = now_ns(CLOCK_THREAD_CPUTIME_ID) - idle_cpu_start;
    sulfur_runtime_configuration config = {.mode = SULFUR_RUNTIME_MANUAL};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_runtime_create(&config, &runtime);
    }
    sulfur_runtime_hook hook = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_runtime_hook_add(runtime, SULFUR_RUNTIME_UPDATE, 0,
                                          count_hook, &observed, &hook);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_runtime_initialize(runtime);
    }
    start = now_ns(CLOCK_MONOTONIC);
    for (uint64_t i = 0U; i < iterations && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_runtime_tick(runtime);
    }
    uint64_t hook_ns = now_ns(CLOCK_MONOTONIC) - start;
    if (runtime != NULL && sulfur_runtime_get_state(runtime) == SULFUR_RUNTIME_RUNNING) {
        sulfur_status end = sulfur_runtime_shutdown(runtime);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    sulfur_runtime_destroy(runtime);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    if (status != SULFUR_STATUS_SUCCESS || dispatched != iterations ||
        observed != iterations * 3U) {
        fprintf(stderr, "Event benchmark failed: %d\n", status);
        return 1;
    }
    printf("immediate_events_per_second=%.0f queued_events_per_second=%.0f "
           "timer_schedule_cancel_per_second=%.0f "
           "runtime_ticks_per_second=%.0f idle_cpu_ns=%llu\n",
           (double)iterations * 1000000000.0 / (double)immediate_ns,
           (double)iterations * 1000000000.0 / (double)queued_ns,
           (double)iterations * 1000000000.0 / (double)timer_ns,
           (double)iterations * 1000000000.0 / (double)hook_ns,
           (unsigned long long)idle_cpu_ns);
    return 0;
}
