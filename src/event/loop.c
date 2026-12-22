#define _GNU_SOURCE

#include "event/event_internal.h"

#include <errno.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/timerfd.h>
#include <unistd.h>
#endif

#ifndef _WIN32
typedef struct loop_source {
    sulfur_event_source id;
    int fd;
    uint32_t interest;
    uint32_t readiness;
    sulfur_event_source_prepare_function prepare;
    sulfur_event_source_ready_function ready;
    sulfur_event_source_cancel_function cancel;
    void *user;
    bool active;
    bool prepared;
} loop_source;

#endif
typedef struct loop_timer {
    sulfur_event_timer id;
    uint64_t deadline;
    uint64_t interval;
    sulfur_event_timer_function callback;
    void *user;
    bool active;
} loop_timer;

struct sulfur_event_loop {
    sulfur_event_context *events;
    pthread_t owner;
#ifdef _WIN32
    HANDLE wake;
    sulfur_status message_status;
    sulfur_event_clock_function clock;
    void *clock_user;
#else
    int epoll_fd;
    int wake_fd;
    int timer_fd;
    sulfur_event_clock_function clock;
    void *clock_user;
    loop_source *sources;
    size_t source_count;
    size_t source_capacity;
    sulfur_event_source next_source;
#endif
    loop_timer *timers;
    size_t timer_count;
    size_t timer_capacity;
    sulfur_event_timer next_timer;
    atomic_bool stopped;
};

static uint64_t monotonic_now(void *user)
{
    (void)user;
    struct timespec now = {0};
    if (sulfur_monotonic_time(&now) != 0) {
        return 0U;
    }
    return (uint64_t)now.tv_sec * 1000000000U + (uint64_t)now.tv_nsec;
}

static bool owner_thread(const sulfur_event_loop *loop)
{
    return loop != NULL && pthread_equal(loop->owner, pthread_self()) != 0;
}

bool sulfur_event_loop_is_owner_thread(const sulfur_event_loop *loop)
{
    return owner_thread(loop);
}

#ifndef _WIN32
static uint32_t epoll_interest(uint32_t interest)
{
    uint32_t flags = EPOLLERR | EPOLLHUP;
    if ((interest & SULFUR_EVENT_READABLE) != 0U) {
        flags |= EPOLLIN;
    }
    if ((interest & SULFUR_EVENT_WRITABLE) != 0U) {
        flags |= EPOLLOUT;
    }
    return flags;
}

static uint32_t public_readiness(uint32_t events)
{
    uint32_t flags = 0U;
    if ((events & EPOLLIN) != 0U) {
        flags |= SULFUR_EVENT_READABLE;
    }
    if ((events & EPOLLOUT) != 0U) {
        flags |= SULFUR_EVENT_WRITABLE;
    }
    if ((events & (EPOLLERR | EPOLLHUP)) != 0U) {
        flags |= SULFUR_EVENT_ERROR;
    }
    return flags;
}

static loop_source *find_source(sulfur_event_loop *loop, sulfur_event_source id)
{
    for (size_t i = 0U; i < loop->source_count; ++i) {
        if (loop->sources[i].active && loop->sources[i].id == id) {
            return &loop->sources[i];
        }
    }
    return NULL;
}

#endif
static loop_timer *find_timer(sulfur_event_loop *loop, sulfur_event_timer id)
{
    for (size_t i = 0U; i < loop->timer_count; ++i) {
        if (loop->timers[i].active && loop->timers[i].id == id) {
            return &loop->timers[i];
        }
    }
    return NULL;
}

static sulfur_status arm_timer(sulfur_event_loop *loop)
{
    if (loop->clock != monotonic_now) {
        return SULFUR_STATUS_SUCCESS;
    }
#ifdef _WIN32
    return SULFUR_STATUS_SUCCESS;
#else
    uint64_t deadline = UINT64_MAX;
    for (size_t i = 0U; i < loop->timer_count; ++i) {
        if (loop->timers[i].active && loop->timers[i].deadline < deadline) {
            deadline = loop->timers[i].deadline;
        }
    }
    struct itimerspec spec = {0};
    if (deadline != UINT64_MAX) {
        spec.it_value.tv_sec = (time_t)(deadline / 1000000000U);
        spec.it_value.tv_nsec = (long)(deadline % 1000000000U);
        if (spec.it_value.tv_sec == 0 && spec.it_value.tv_nsec == 0) {
            spec.it_value.tv_nsec = 1L;
        }
    }
    return timerfd_settime(loop->timer_fd, TFD_TIMER_ABSTIME,
                           &spec, NULL) == 0
        ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INITIALIZATION_FAILED;
#endif
}

static sulfur_status process_timers(sulfur_event_loop *loop)
{
    for (size_t handled = 0U; handled < 64U; ++handled) {
        uint64_t now = loop->clock(loop->clock_user);
        loop_timer *due = NULL;
        for (size_t i = 0U; i < loop->timer_count; ++i) {
            if (loop->timers[i].active && loop->timers[i].deadline <= now &&
                (due == NULL || loop->timers[i].deadline < due->deadline)) {
                due = &loop->timers[i];
            }
        }
        if (due == NULL) {
            break;
        }
        sulfur_event_timer_function callback = due->callback;
        void *user = due->user;
        if (due->interval == 0U) {
            due->active = false;
        } else {
            due->deadline = UINT64_MAX - now < due->interval
                ? UINT64_MAX : now + due->interval;
        }
        callback(user);
    }
    return arm_timer(loop);
}

sulfur_status sulfur_event_loop_create(sulfur_event_context *context,
                                        const sulfur_event_loop_configuration *config,
                                        sulfur_event_loop **loop)
{
    if (context == NULL || loop == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *loop = NULL;
    sulfur_event_loop *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->events = context;
    created->owner = pthread_self();
#ifndef _WIN32
    created->epoll_fd = -1;
    created->wake_fd = -1;
    created->timer_fd = -1;
    created->next_source = 2U;
#endif
    created->next_timer = 1U;
    created->clock = config != NULL && config->clock != NULL
        ? config->clock : monotonic_now;
    created->clock_user = config != NULL ? config->clock_user : NULL;
    atomic_init(&created->stopped, false);
#ifdef _WIN32
    created->wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (created->wake == NULL) {
        sulfur_event_loop_destroy(created);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
#else
    created->epoll_fd = epoll_create1(EPOLL_CLOEXEC);
    created->wake_fd = eventfd(0U, EFD_CLOEXEC | EFD_NONBLOCK);
    created->timer_fd = timerfd_create(CLOCK_MONOTONIC,
                                        TFD_CLOEXEC | TFD_NONBLOCK);
    if (created->epoll_fd < 0 || created->wake_fd < 0 ||
        created->timer_fd < 0) {
        sulfur_event_loop_destroy(created);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    const struct epoll_event wake_event = {
        .events = EPOLLIN, .data.u64 = 0U,
    };
    const struct epoll_event timer_event = {
        .events = EPOLLIN, .data.u64 = 1U,
    };
    struct epoll_event wake = wake_event;
    struct epoll_event timer = timer_event;
    if (epoll_ctl(created->epoll_fd, EPOLL_CTL_ADD,
                  created->wake_fd, &wake) != 0 ||
        epoll_ctl(created->epoll_fd, EPOLL_CTL_ADD,
                  created->timer_fd, &timer) != 0) {
        sulfur_event_loop_destroy(created);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
#endif
    (void)pthread_mutex_lock(&context->mutex);
    if (context->loop != NULL) {
        (void)pthread_mutex_unlock(&context->mutex);
        sulfur_event_loop_destroy(created);
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    context->loop = created;
    (void)pthread_mutex_unlock(&context->mutex);
    *loop = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_event_loop_destroy(sulfur_event_loop *loop)
{
    if (loop == NULL) {
        return;
    }
    if (loop->events != NULL) {
        (void)pthread_mutex_lock(&loop->events->mutex);
        if (loop->events->loop == loop) {
            loop->events->loop = NULL;
        }
        (void)pthread_mutex_unlock(&loop->events->mutex);
    }
#ifdef _WIN32
    if (loop->wake != NULL) {
        CloseHandle(loop->wake);
    }
#else
    for (size_t i = 0U; i < loop->source_count; ++i) {
        if (loop->sources[i].active && loop->sources[i].prepared &&
            loop->sources[i].cancel != NULL) {
            loop->sources[i].cancel(loop->sources[i].user);
        }
    }
    free(loop->sources);
    if (loop->timer_fd >= 0) {
        (void)close(loop->timer_fd);
    }
    if (loop->wake_fd >= 0) {
        (void)close(loop->wake_fd);
    }
    if (loop->epoll_fd >= 0) {
        (void)close(loop->epoll_fd);
    }
#endif
    free(loop->timers);
    free(loop);
}

uint64_t sulfur_event_loop_now_nanoseconds(const sulfur_event_loop *loop)
{
    return owner_thread(loop) ? loop->clock(loop->clock_user) : 0U;
}

sulfur_status sulfur_event_loop_get_events(sulfur_event_loop *loop,
                                            sulfur_event_context **events)
{
    if (loop == NULL || events == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *events = loop->events;
    return SULFUR_STATUS_SUCCESS;
}

#ifdef _WIN32
sulfur_status sulfur_event_loop_add_source(sulfur_event_loop *loop, int fd,
    uint32_t interest, sulfur_event_source_prepare_function prepare,
    sulfur_event_source_ready_function ready, sulfur_event_source_cancel_function cancel,
    void *user, sulfur_event_source *source)
{
    (void)fd;
    (void)interest;
    (void)prepare;
    (void)ready;
    (void)cancel;
    (void)user;
    return owner_thread(loop) && source != NULL ? SULFUR_STATUS_UNSUPPORTED
                                               : SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_event_loop_update_source(sulfur_event_loop *loop,
    sulfur_event_source source, uint32_t interest)
{
    (void)source;
    (void)interest;
    return owner_thread(loop) ? SULFUR_STATUS_UNSUPPORTED : SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_event_loop_remove_source(sulfur_event_loop *loop,
    sulfur_event_source source)
{
    (void)source;
    return owner_thread(loop) ? SULFUR_STATUS_UNSUPPORTED : SULFUR_STATUS_INVALID_ARGUMENT;
}

void sulfur_event_loop_report_status(sulfur_event_loop *loop, sulfur_status status)
{
    if (loop != NULL && loop->message_status == SULFUR_STATUS_SUCCESS) {
        loop->message_status = status;
    }
}

static sulfur_status collect_messages(sulfur_event_loop *loop, int timeout_ms)
{
    DWORD timeout = timeout_ms < 0 ? INFINITE : (DWORD)timeout_ms;
    if (loop->clock == monotonic_now) {
        uint64_t now = loop->clock(loop->clock_user);
        for (size_t i = 0U; i < loop->timer_count; ++i) {
            const loop_timer *timer = &loop->timers[i];
            if (timer->active) {
                uint64_t delay = timer->deadline > now ? timer->deadline - now : 0U;
                uint64_t ms = delay / 1000000U + (delay % 1000000U != 0U);
                if (ms < timeout) {
                    timeout = (DWORD)ms;
                }
            }
        }
    }
    if (loop->message_status == SULFUR_STATUS_SUCCESS &&
        MsgWaitForMultipleObjectsEx(1U, &loop->wake, timeout, QS_ALLINPUT,
            MWMO_INPUTAVAILABLE) == WAIT_FAILED) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    MSG message;
    while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
        if (message.message == WM_QUIT) {
            atomic_store(&loop->stopped, true);
            break;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    sulfur_status status = loop->message_status;
    loop->message_status = SULFUR_STATUS_SUCCESS;
    return status;
}

#else
sulfur_status sulfur_event_loop_add_source(sulfur_event_loop *loop, int fd,
    uint32_t interest, sulfur_event_source_prepare_function prepare,
    sulfur_event_source_ready_function ready, sulfur_event_source_cancel_function cancel,
    void *user, sulfur_event_source *source)
{
    if (!owner_thread(loop) || fd < 0 || ready == NULL || source == NULL ||
        (interest & ~(SULFUR_EVENT_READABLE | SULFUR_EVENT_WRITABLE)) != 0U ||
        loop->next_source == UINT64_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t slot = loop->source_count;
    for (size_t i = 0U; i < loop->source_count; ++i) {
        if (!loop->sources[i].active) {
            slot = i;
            break;
        }
    }
    if (slot == loop->source_count && loop->source_count == loop->source_capacity) {
        size_t capacity = loop->source_capacity == 0U
            ? 8U : loop->source_capacity * 2U;
        if (capacity < loop->source_capacity ||
            capacity > SIZE_MAX / sizeof(*loop->sources)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        void *grown = realloc(loop->sources, capacity * sizeof(*loop->sources));
        if (grown == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        loop->sources = grown;
        loop->source_capacity = capacity;
    }
    sulfur_event_source id = loop->next_source++;
    struct epoll_event event = {
        .events = epoll_interest(interest), .data.u64 = id,
    };
    if (epoll_ctl(loop->epoll_fd, EPOLL_CTL_ADD, fd, &event) != 0) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    loop->sources[slot] = (loop_source){
        .id = id, .fd = fd, .interest = interest, .prepare = prepare,
        .ready = ready, .cancel = cancel, .user = user, .active = true,
    };
    if (slot == loop->source_count) {
        ++loop->source_count;
    }
    *source = id;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_event_loop_update_source(sulfur_event_loop *loop,
    sulfur_event_source source, uint32_t interest)
{
    if (!owner_thread(loop) ||
        (interest & ~(SULFUR_EVENT_READABLE | SULFUR_EVENT_WRITABLE)) != 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    loop_source *entry = find_source(loop, source);
    if (entry == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct epoll_event event = {
        .events = epoll_interest(interest), .data.u64 = source,
    };
    if (epoll_ctl(loop->epoll_fd, EPOLL_CTL_MOD, entry->fd, &event) != 0) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    entry->interest = interest;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_event_loop_remove_source(sulfur_event_loop *loop,
    sulfur_event_source source)
{
    if (!owner_thread(loop)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    loop_source *entry = find_source(loop, source);
    if (entry == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (entry->prepared && entry->cancel != NULL) {
        entry->cancel(entry->user);
    }
    entry->active = false;
    return epoll_ctl(loop->epoll_fd, EPOLL_CTL_DEL,
                     entry->fd, NULL) == 0
        ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INITIALIZATION_FAILED;
}

#endif
static sulfur_status collect(sulfur_event_loop *loop, int timeout_ms)
{
    if (!owner_thread(loop)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (atomic_load(&loop->stopped)) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = process_timers(loop);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    size_t pending = 0U;
    status = sulfur_event_pending(loop->events, &pending, NULL);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (pending != 0U) {
        timeout_ms = 0;
    }
#ifdef _WIN32
    status = collect_messages(loop, timeout_ms);
#else
    size_t count = loop->source_count;
    sulfur_event_source *snapshot = count == 0U
        ? NULL : malloc(count * sizeof(*snapshot));
    if (count != 0U && snapshot == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (size_t i = 0U; i < count; ++i) {
        snapshot[i] = loop->sources[i].active ? loop->sources[i].id : 0U;
        if (loop->sources[i].active) {
            loop->sources[i].prepared = true;
            loop->sources[i].readiness = 0U;
            if (loop->sources[i].prepare != NULL) {
                uint32_t interest = loop->sources[i].interest;
                status = loop->sources[i].prepare(loop->sources[i].user,
                                                   &interest);
                if (status != SULFUR_STATUS_SUCCESS) {
                    count = i + 1U;
                    break;
                }
                if (interest != loop->sources[i].interest) {
                    status = sulfur_event_loop_update_source(loop,
                        loop->sources[i].id, interest);
                    if (status != SULFUR_STATUS_SUCCESS) {
                        count = i + 1U;
                        break;
                    }
                }
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        struct epoll_event notifications[32];
        int received = epoll_wait(loop->epoll_fd, notifications, 32,
                                   timeout_ms);
        if (received < 0 && errno != EINTR) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        for (int i = 0; i < received; ++i) {
            uint64_t id = notifications[i].data.u64;
            if (id == 0U || id == 1U) {
                uint64_t ignored = 0U;
                int fd = id == 0U ? loop->wake_fd : loop->timer_fd;
                (void)read(fd, &ignored, sizeof(ignored));
            } else {
                loop_source *source = find_source(loop, id);
                if (source != NULL) {
                    source->readiness |= public_readiness(notifications[i].events);
                }
            }
        }
    }
    for (size_t i = 0U; i < count; ++i) {
        loop_source *source = find_source(loop, snapshot[i]);
        if (source == NULL || !source->prepared) {
            continue;
        }
        source->prepared = false;
        if (source->readiness == 0U) {
            if (source->cancel != NULL) {
                source->cancel(source->user);
            }
        } else if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_status result = source->ready(source->user,
                                                  source->readiness);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = result;
            }
        } else if (source->cancel != NULL) {
            source->cancel(source->user);
        }
    }
    free(snapshot);
#endif
    if (status == SULFUR_STATUS_SUCCESS) {
        status = process_timers(loop);
    }
    return status;
}

sulfur_status sulfur_event_loop_poll(sulfur_event_loop *loop)
{
    return collect(loop, 0);
}

sulfur_status sulfur_event_loop_wait(sulfur_event_loop *loop)
{
    return collect(loop, -1);
}

sulfur_status sulfur_event_loop_wait_timeout(sulfur_event_loop *loop,
                                              uint64_t timeout_ns)
{
    int timeout_ms = timeout_ns / 1000000U >= INT_MAX
        ? INT_MAX : (int)((timeout_ns + 999999U) / 1000000U);
    return collect(loop, timeout_ms);
}

sulfur_status sulfur_event_loop_dispatch(sulfur_event_loop *loop,
                                          size_t limit, size_t *dispatched)
{
    return owner_thread(loop)
        ? sulfur_event_dispatch(loop->events, limit, dispatched)
        : SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_event_loop_wake(sulfur_event_loop *loop)
{
    if (loop == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
#ifdef _WIN32
    return SetEvent(loop->wake) ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INITIALIZATION_FAILED;
#else
    uint64_t signal = 1U;
    ssize_t written = write(loop->wake_fd, &signal, sizeof(signal));
    return written == (ssize_t)sizeof(signal) ||
           (written < 0 && errno == EAGAIN)
        ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INITIALIZATION_FAILED;
#endif
}

sulfur_status sulfur_event_loop_stop(sulfur_event_loop *loop)
{
    if (loop == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    atomic_store(&loop->stopped, true);
    return sulfur_event_loop_wake(loop);
}

bool sulfur_event_loop_stopped(const sulfur_event_loop *loop)
{
    return loop != NULL && atomic_load(&loop->stopped);
}

static sulfur_status add_timer(sulfur_event_loop *loop, uint64_t delay_ns,
    uint64_t interval_ns, sulfur_event_timer_function callback, void *user,
    sulfur_event_timer *timer)
{
    if (!owner_thread(loop) || callback == NULL || timer == NULL ||
        loop->next_timer == UINT64_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t now = loop->clock(loop->clock_user);
    if (UINT64_MAX - now < delay_ns) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    size_t slot = loop->timer_count;
    for (size_t i = 0U; i < loop->timer_count; ++i) {
        if (!loop->timers[i].active) {
            slot = i;
            break;
        }
    }
    if (slot == loop->timer_count && loop->timer_count == loop->timer_capacity) {
        size_t capacity = loop->timer_capacity == 0U
            ? 8U : loop->timer_capacity * 2U;
        if (capacity < loop->timer_capacity ||
            capacity > SIZE_MAX / sizeof(*loop->timers)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        void *grown = realloc(loop->timers, capacity * sizeof(*loop->timers));
        if (grown == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        loop->timers = grown;
        loop->timer_capacity = capacity;
    }
    sulfur_event_timer id = loop->next_timer++;
    loop->timers[slot] = (loop_timer){
        .id = id, .deadline = now + delay_ns, .interval = interval_ns,
        .callback = callback, .user = user, .active = true,
    };
    if (slot == loop->timer_count) {
        ++loop->timer_count;
    }
    sulfur_status status = arm_timer(loop);
    if (status != SULFUR_STATUS_SUCCESS) {
        loop->timers[slot].active = false;
        return status;
    }
    *timer = id;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_event_loop_after(sulfur_event_loop *loop, uint64_t delay_ns,
    sulfur_event_timer_function callback, void *user, sulfur_event_timer *timer)
{
    return add_timer(loop, delay_ns, 0U, callback, user, timer);
}

sulfur_status sulfur_event_loop_every(sulfur_event_loop *loop, uint64_t interval_ns,
    sulfur_event_timer_function callback, void *user, sulfur_event_timer *timer)
{
    if (interval_ns == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return add_timer(loop, interval_ns, interval_ns, callback, user, timer);
}

sulfur_status sulfur_event_loop_cancel_timer(sulfur_event_loop *loop,
                                              sulfur_event_timer timer)
{
    if (!owner_thread(loop)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    loop_timer *entry = find_timer(loop, timer);
    if (entry == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    entry->active = false;
    return arm_timer(loop);
}

sulfur_status sulfur_event_loop_reschedule_timer(sulfur_event_loop *loop,
    sulfur_event_timer timer, uint64_t delay_ns)
{
    if (!owner_thread(loop)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    loop_timer *entry = find_timer(loop, timer);
    if (entry == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t now = loop->clock(loop->clock_user);
    if (UINT64_MAX - now < delay_ns) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    entry->deadline = now + delay_ns;
    return arm_timer(loop);
}
