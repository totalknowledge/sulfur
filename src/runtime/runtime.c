#define _POSIX_C_SOURCE 200809L

#include <sulfur/runtime.h>

#include "platform/platform_internal.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <time.h>

typedef struct runtime_phase_entry {
    sulfur_runtime_phase id;
    sulfur_runtime_phase after;
    sulfur_runtime_phase before;
} runtime_phase_entry;

typedef struct runtime_hook_entry {
    sulfur_runtime_hook id;
    sulfur_runtime_phase phase;
    sulfur_runtime_hook_function callback;
    void *user;
    int priority;
    bool active;
    bool enabled;
} runtime_hook_entry;

struct sulfur_runtime {
    sulfur_event_context *events;
    sulfur_event_loop *loop;
    pthread_t owner;
    sulfur_runtime_configuration config;
    sulfur_event_clock_function clock;
    void *clock_user;
    runtime_phase_entry *phases;
    sulfur_runtime_phase *order;
    size_t phase_count;
    runtime_hook_entry *hooks;
    size_t hook_count;
    size_t hook_capacity;
    sulfur_runtime_phase next_phase;
    sulfur_runtime_hook next_hook;
    sulfur_runtime_context current;
    uint64_t started_at;
    uint64_t last_tick_at;
    uint64_t last_frame_at;
    uint64_t accumulator;
    atomic_bool stop_requested;
    atomic_bool render_requested;
    _Atomic sulfur_runtime_state state;
};

static uint64_t runtime_now(void *user)
{
    (void)user;
    struct timespec now = {0};
    if (sulfur_monotonic_time(&now) != 0) {
        return 0U;
    }
    return (uint64_t)now.tv_sec * 1000000000U + (uint64_t)now.tv_nsec;
}

static bool runtime_owner(const sulfur_runtime *runtime)
{
    return runtime != NULL && pthread_equal(runtime->owner, pthread_self()) != 0;
}

static size_t phase_index(const sulfur_runtime *runtime,
                          sulfur_runtime_phase phase)
{
    for (size_t i = 0U; i < runtime->phase_count; ++i) {
        if (runtime->phases[i].id == phase) {
            return i;
        }
    }
    return runtime->phase_count;
}

static sulfur_status sort_phases(sulfur_runtime *runtime)
{
    size_t count = runtime->phase_count;
    uint32_t *indegree = calloc(count, sizeof(*indegree));
    bool *used = calloc(count, sizeof(*used));
    sulfur_runtime_phase *order = malloc(count * sizeof(*order));
    if (indegree == NULL || used == NULL || order == NULL) {
        free(indegree);
        free(used);
        free(order);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (size_t i = 1U; i < 13U; ++i) {
        ++indegree[i];
    }
    for (size_t i = 13U; i < count; ++i) {
        ++indegree[i];
        ++indegree[phase_index(runtime, runtime->phases[i].before)];
    }
    for (size_t step = 0U; step < count; ++step) {
        size_t chosen = count;
        for (size_t i = 0U; i < count; ++i) {
            if (!used[i] && indegree[i] == 0U) {
                chosen = i;
                break;
            }
        }
        if (chosen == count) {
            free(indegree);
            free(used);
            free(order);
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        used[chosen] = true;
        order[step] = runtime->phases[chosen].id;
        if (chosen < 12U) {
            --indegree[chosen + 1U];
        }
        for (size_t i = 13U; i < count; ++i) {
            if (runtime->phases[i].after == runtime->phases[chosen].id) {
                --indegree[i];
            }
            if (i == chosen) {
                --indegree[phase_index(runtime, runtime->phases[i].before)];
            }
        }
    }
    free(indegree);
    free(used);
    free(runtime->order);
    runtime->order = order;
    return SULFUR_STATUS_SUCCESS;
}

static int compare_hooks(const void *left, const void *right)
{
    const runtime_hook_entry *a = left;
    const runtime_hook_entry *b = right;
    if (a->priority != b->priority) {
        return a->priority > b->priority ? -1 : 1;
    }
    return a->id < b->id ? -1 : a->id > b->id;
}

static sulfur_status execute_hooks(sulfur_runtime *runtime,
                                    sulfur_runtime_phase phase)
{
    size_t count = 0U;
    for (size_t i = 0U; i < runtime->hook_count; ++i) {
        if (runtime->hooks[i].active && runtime->hooks[i].enabled &&
            runtime->hooks[i].phase == phase) {
            ++count;
        }
    }
    runtime_hook_entry *snapshot = count == 0U
        ? NULL : malloc(count * sizeof(*snapshot));
    if (count != 0U && snapshot == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t used = 0U;
    for (size_t i = 0U; i < runtime->hook_count; ++i) {
        if (runtime->hooks[i].active && runtime->hooks[i].enabled &&
            runtime->hooks[i].phase == phase) {
            snapshot[used++] = runtime->hooks[i];
        }
    }
    if (count > 1U) {
        qsort(snapshot, count, sizeof(*snapshot), compare_hooks);
    }
    runtime->current.phase = phase;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < count; ++i) {
        bool active = false;
        for (size_t j = 0U; j < runtime->hook_count; ++j) {
            if (runtime->hooks[j].active && runtime->hooks[j].enabled &&
                runtime->hooks[j].id == snapshot[i].id) {
                active = true;
                break;
            }
        }
        if (active) {
            status = snapshot[i].callback(runtime, &runtime->current,
                                           snapshot[i].user);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
        }
    }
    free(snapshot);
    return status;
}

static sulfur_status execute_phase(sulfur_runtime *runtime,
                                    sulfur_runtime_phase phase)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (phase == SULFUR_RUNTIME_POLL) {
        status = sulfur_event_loop_poll(runtime->loop);
    } else if (phase == SULFUR_RUNTIME_DISPATCH) {
        status = sulfur_event_loop_dispatch(runtime->loop, 0U, NULL);
    }
    return status == SULFUR_STATUS_SUCCESS
        ? execute_hooks(runtime, phase) : status;
}

sulfur_status sulfur_runtime_create(const sulfur_runtime_configuration *config,
                                     sulfur_runtime **runtime)
{
    if (runtime == NULL || (config != NULL &&
        (config->mode < SULFUR_RUNTIME_CONTINUOUS ||
         config->mode > SULFUR_RUNTIME_MANUAL ||
         (config->mode == SULFUR_RUNTIME_FIXED_RATE &&
          config->tick_interval_ns == 0U)))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *runtime = NULL;
    sulfur_runtime *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->owner = pthread_self();
    created->config = config != NULL ? *config : (sulfur_runtime_configuration){0};
    if (created->config.max_elapsed_ns == 0U) {
        created->config.max_elapsed_ns = 250000000U;
    }
    if (created->config.max_fixed_updates == 0U) {
        created->config.max_fixed_updates = 5U;
    }
    created->clock = created->config.clock != NULL
        ? created->config.clock : runtime_now;
    created->clock_user = created->config.clock_user;
    created->next_phase = 14U;
    created->next_hook = 1U;
    atomic_init(&created->state, SULFUR_RUNTIME_CREATED);
    atomic_init(&created->stop_requested, false);
    atomic_init(&created->render_requested, false);
    created->phase_count = 13U;
    created->phases = calloc(13U, sizeof(*created->phases));
    if (created->phases == NULL) {
        free(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (size_t i = 0U; i < 13U; ++i) {
        created->phases[i].id = i + 1U;
    }
    sulfur_status status = sort_phases(created);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_context_create(NULL, &created->events);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_event_loop_configuration loop_config = {
            .clock = created->clock, .clock_user = created->clock_user,
        };
        status = sulfur_event_loop_create(created->events, &loop_config,
                                          &created->loop);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_runtime_destroy(created);
        return status;
    }
    *runtime = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_runtime_destroy(sulfur_runtime *runtime)
{
    if (runtime == NULL) {
        return;
    }
    if (atomic_load(&runtime->state) == SULFUR_RUNTIME_RUNNING &&
        runtime_owner(runtime)) {
        (void)sulfur_runtime_shutdown(runtime);
    }
    sulfur_event_loop_destroy(runtime->loop);
    sulfur_event_context_destroy(runtime->events);
    free(runtime->hooks);
    free(runtime->phases);
    free(runtime->order);
    free(runtime);
}

sulfur_status sulfur_runtime_get_events(sulfur_runtime *runtime,
                                         sulfur_event_context **events)
{
    if (runtime == NULL || events == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *events = runtime->events;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_runtime_get_event_loop(sulfur_runtime *runtime,
                                             sulfur_event_loop **loop)
{
    if (runtime == NULL || loop == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *loop = runtime->loop;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_runtime_set_frame_rate_limit(sulfur_runtime *runtime, double frames_per_second)
{
    if (!runtime_owner(runtime)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!(frames_per_second >= 0.0 && frames_per_second <= 1000000000.0)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint64_t interval = 0U;
    if (frames_per_second != 0.0) {
        long double duration = 1000000000.0L / (long double)frames_per_second;
        if (duration >= 0x1p64L) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        interval = (uint64_t)duration;
        if (duration > (long double)interval) {
            if (interval == UINT64_MAX) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            ++interval;
        }
    }
    runtime->config.frame_interval_ns = interval;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_runtime_get_frame_rate_limit(const sulfur_runtime *runtime, double *frames_per_second)
{
    if (!runtime_owner(runtime) || frames_per_second == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t interval = runtime->config.frame_interval_ns;
    *frames_per_second = interval == 0U ? 0.0 : 1000000000.0 / (double)interval;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_runtime_on(sulfur_runtime *runtime,
    const sulfur_event_type *type, int priority, sulfur_event_handler_function handler,
    void *user, sulfur_event_subscription *subscription)
{
    return runtime == NULL ? SULFUR_STATUS_INVALID_ARGUMENT
        : sulfur_event_on(runtime->events, type, priority, handler, user,
                          subscription);
}

sulfur_status sulfur_runtime_add_phase(sulfur_runtime *runtime,
    sulfur_runtime_phase after, sulfur_runtime_phase before,
    sulfur_runtime_phase *phase)
{
    if (!runtime_owner(runtime) || phase == NULL || after == before ||
        phase_index(runtime, after) == runtime->phase_count ||
        phase_index(runtime, before) == runtime->phase_count ||
        runtime->next_phase == UINT64_MAX ||
        atomic_load(&runtime->state) != SULFUR_RUNTIME_CREATED) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (runtime->phase_count == SIZE_MAX / sizeof(*runtime->phases)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    size_t count = runtime->phase_count;
    void *grown = realloc(runtime->phases,
                          (count + 1U) * sizeof(*runtime->phases));
    if (grown == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    runtime->phases = grown;
    sulfur_runtime_phase id = runtime->next_phase;
    runtime->phases[count] = (runtime_phase_entry){
        .id = id, .after = after, .before = before,
    };
    runtime->phase_count = count + 1U;
    sulfur_status status = sort_phases(runtime);
    if (status != SULFUR_STATUS_SUCCESS) {
        runtime->phase_count = count;
        return status;
    }
    ++runtime->next_phase;
    *phase = id;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_runtime_hook_add(sulfur_runtime *runtime,
    sulfur_runtime_phase phase, int priority, sulfur_runtime_hook_function callback,
    void *user, sulfur_runtime_hook *hook)
{
    if (!runtime_owner(runtime) || callback == NULL || hook == NULL ||
        phase_index(runtime, phase) == runtime->phase_count ||
        runtime->next_hook == UINT64_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t slot = runtime->hook_count;
    for (size_t i = 0U; i < runtime->hook_count; ++i) {
        if (!runtime->hooks[i].active) {
            slot = i;
            break;
        }
    }
    if (slot == runtime->hook_count &&
        runtime->hook_count == runtime->hook_capacity) {
        size_t capacity = runtime->hook_capacity == 0U
            ? 8U : runtime->hook_capacity * 2U;
        if (capacity < runtime->hook_capacity ||
            capacity > SIZE_MAX / sizeof(*runtime->hooks)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        void *grown = realloc(runtime->hooks,
                              capacity * sizeof(*runtime->hooks));
        if (grown == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        runtime->hooks = grown;
        runtime->hook_capacity = capacity;
    }
    sulfur_runtime_hook id = runtime->next_hook++;
    runtime->hooks[slot] = (runtime_hook_entry){
        .id = id, .phase = phase, .callback = callback, .user = user,
        .priority = priority, .active = true, .enabled = true,
    };
    if (slot == runtime->hook_count) {
        ++runtime->hook_count;
    }
    *hook = id;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_runtime_hook_remove(sulfur_runtime *runtime,
                                          sulfur_runtime_hook hook)
{
    if (!runtime_owner(runtime) || hook == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0U; i < runtime->hook_count; ++i) {
        if (runtime->hooks[i].active && runtime->hooks[i].id == hook) {
            runtime->hooks[i].active = false;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_runtime_hook_enable(sulfur_runtime *runtime,
                                          sulfur_runtime_hook hook, bool enabled)
{
    if (!runtime_owner(runtime) || hook == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0U; i < runtime->hook_count; ++i) {
        if (runtime->hooks[i].active && runtime->hooks[i].id == hook) {
            runtime->hooks[i].enabled = enabled;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_runtime_initialize(sulfur_runtime *runtime)
{
    if (!runtime_owner(runtime) ||
        atomic_load(&runtime->state) != SULFUR_RUNTIME_CREATED) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    atomic_store(&runtime->state, SULFUR_RUNTIME_INITIALIZING);
    runtime->started_at = runtime->clock(runtime->clock_user);
    runtime->last_tick_at = runtime->started_at;
    runtime->last_frame_at = runtime->started_at;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < runtime->phase_count &&
         runtime->order[i] != SULFUR_RUNTIME_BEGIN_TICK; ++i) {
        status = execute_phase(runtime, runtime->order[i]);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        atomic_store(&runtime->state, SULFUR_RUNTIME_CLEANING_UP);
        (void)execute_phase(runtime, SULFUR_RUNTIME_CLEANUP);
        atomic_store(&runtime->state, SULFUR_RUNTIME_STOPPED);
        return status;
    }
    atomic_store(&runtime->state, SULFUR_RUNTIME_RUNNING);
    return SULFUR_STATUS_SUCCESS;
}

static uint64_t time_until_frame(const sulfur_runtime *runtime, uint64_t now)
{
    uint64_t interval = runtime->config.frame_interval_ns;
    if (now < runtime->last_frame_at || now - runtime->last_frame_at >= interval) {
        return 0U;
    }
    return interval - (now - runtime->last_frame_at);
}

sulfur_status sulfur_runtime_tick(sulfur_runtime *runtime)
{
    if (!runtime_owner(runtime) ||
        atomic_load(&runtime->state) != SULFUR_RUNTIME_RUNNING) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t now = runtime->clock(runtime->clock_user);
    uint64_t elapsed = now >= runtime->last_tick_at
        ? now - runtime->last_tick_at : 0U;
    runtime->last_tick_at = now;
    runtime->current.delta_ns = elapsed;
    runtime->current.elapsed_ns = now >= runtime->started_at
        ? now - runtime->started_at : 0U;
    runtime->current.fixed_delta_ns = runtime->config.fixed_delta_ns;
    uint64_t clamped = elapsed < runtime->config.max_elapsed_ns
        ? elapsed : runtime->config.max_elapsed_ns;
    runtime->accumulator = UINT64_MAX - runtime->accumulator < clamped
        ? UINT64_MAX : runtime->accumulator + clamped;
    bool render = false;
    uint64_t frame_at = now;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    bool in_tick = false;
    for (size_t i = 0U; i < runtime->phase_count; ++i) {
        sulfur_runtime_phase phase = runtime->order[i];
        if (phase == SULFUR_RUNTIME_BEGIN_TICK) {
            in_tick = true;
        }
        if (!in_tick) {
            continue;
        }
        if (phase == SULFUR_RUNTIME_SHUTDOWN || phase == SULFUR_RUNTIME_CLEANUP) {
            break;
        }
        if (phase == SULFUR_RUNTIME_FIXED_UPDATE) {
            uint32_t updates = 0U;
            while (runtime->config.fixed_delta_ns != 0U &&
                   runtime->accumulator >= runtime->config.fixed_delta_ns &&
                   updates < runtime->config.max_fixed_updates) {
                runtime->current.delta_ns = runtime->config.fixed_delta_ns;
                status = execute_hooks(runtime, phase);
                if (status != SULFUR_STATUS_SUCCESS) {
                    break;
                }
                runtime->accumulator -= runtime->config.fixed_delta_ns;
                runtime->current.simulation_time_ns += runtime->config.fixed_delta_ns;
                ++updates;
            }
            runtime->current.delta_ns = elapsed;
            if (runtime->config.fixed_delta_ns != 0U &&
                runtime->accumulator >= runtime->config.fixed_delta_ns) {
                runtime->accumulator %= runtime->config.fixed_delta_ns;
            }
            runtime->current.interpolation = runtime->config.fixed_delta_ns == 0U
                ? 0.0 : (double)runtime->accumulator /
                        (double)runtime->config.fixed_delta_ns;
        } else if (phase == SULFUR_RUNTIME_PREPARE) {
            frame_at = runtime->clock(runtime->clock_user);
            if (time_until_frame(runtime, frame_at) == 0U) {
                bool requested = atomic_exchange(&runtime->render_requested, false);
                render = requested || !runtime->config.render_on_demand;
            } else if (runtime->config.mode == SULFUR_RUNTIME_EVENT_DRIVEN &&
                !runtime->config.render_on_demand) {
                atomic_store(&runtime->render_requested, true);
            }
            if (render) {
                status = execute_phase(runtime, phase);
            }
        } else if ((phase == SULFUR_RUNTIME_RENDER ||
                    phase == SULFUR_RUNTIME_PRESENT) && !render) {
            continue;
        } else {
            if (phase == SULFUR_RUNTIME_RENDER &&
                runtime->config.external_pace != NULL) {
                status = runtime->config.external_pace(
                    runtime->config.pace_user);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                if (phase == SULFUR_RUNTIME_RENDER) {
                    frame_at = runtime->clock(runtime->clock_user);
                }
                status = execute_phase(runtime, phase);
            }
        }
        if (status != SULFUR_STATUS_SUCCESS ||
            atomic_load(&runtime->stop_requested)) {
            break;
        }
        if (phase == SULFUR_RUNTIME_END_TICK) {
            break;
        }
    }
    if (render && status == SULFUR_STATUS_SUCCESS) {
        runtime->last_frame_at = frame_at;
        ++runtime->current.frame;
    }
    ++runtime->current.tick;
    if (status != SULFUR_STATUS_SUCCESS) {
        (void)sulfur_runtime_request_stop(runtime);
    }
    return status;
}

sulfur_status sulfur_runtime_request_render(sulfur_runtime *runtime)
{
    if (runtime == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    atomic_store(&runtime->render_requested, true);
    return sulfur_event_loop_wake(runtime->loop);
}

sulfur_status sulfur_runtime_request_stop(sulfur_runtime *runtime)
{
    if (runtime == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    atomic_store(&runtime->stop_requested, true);
    return sulfur_event_loop_stop(runtime->loop);
}

sulfur_status sulfur_runtime_shutdown(sulfur_runtime *runtime)
{
    if (!runtime_owner(runtime) ||
        atomic_load(&runtime->state) != SULFUR_RUNTIME_RUNNING) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    atomic_store(&runtime->state, SULFUR_RUNTIME_STOPPING);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    bool in_shutdown = false;
    for (size_t i = 0U; i < runtime->phase_count; ++i) {
        sulfur_runtime_phase phase = runtime->order[i];
        if (phase == SULFUR_RUNTIME_SHUTDOWN) {
            in_shutdown = true;
        }
        if (!in_shutdown) {
            continue;
        }
        if (phase == SULFUR_RUNTIME_CLEANUP) {
            atomic_store(&runtime->state, SULFUR_RUNTIME_CLEANING_UP);
            sulfur_status cleanup = execute_phase(runtime,
                                                   SULFUR_RUNTIME_CLEANUP);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = cleanup;
            }
            break;
        }
        sulfur_status result = execute_phase(runtime, phase);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = result;
        }
    }
    atomic_store(&runtime->state, SULFUR_RUNTIME_STOPPED);
    return status;
}

sulfur_status sulfur_runtime_run(sulfur_runtime *runtime)
{
    if (!runtime_owner(runtime) ||
        runtime->config.mode == SULFUR_RUNTIME_MANUAL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_runtime_initialize(runtime);
    while (status == SULFUR_STATUS_SUCCESS &&
           !atomic_load(&runtime->stop_requested)) {
        if (runtime->config.mode == SULFUR_RUNTIME_EVENT_DRIVEN) {
            bool render_pending = atomic_load(&runtime->render_requested);
            uint64_t fixed_delta = runtime->config.fixed_delta_ns;
            if (!render_pending && fixed_delta == 0U) {
                status = sulfur_event_loop_wait(runtime->loop);
            } else {
                uint64_t remaining = UINT64_MAX;
                if (fixed_delta != 0U) {
                    remaining = fixed_delta > runtime->accumulator
                        ? fixed_delta - runtime->accumulator : 0U;
                }
                if (render_pending) {
                    uint64_t frame_remaining = time_until_frame(runtime, runtime->clock(runtime->clock_user));
                    if (frame_remaining < remaining) {
                        remaining = frame_remaining;
                    }
                }
                status = sulfur_event_loop_wait_timeout(runtime->loop, remaining);
            }
        } else if (runtime->config.mode == SULFUR_RUNTIME_FIXED_RATE) {
            uint64_t now = runtime->clock(runtime->clock_user);
            uint64_t next = runtime->last_tick_at +
                            runtime->config.tick_interval_ns;
            if (next > now) {
                status = sulfur_event_loop_wait_timeout(runtime->loop,
                                                         next - now);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS &&
            !atomic_load(&runtime->stop_requested)) {
            status = sulfur_runtime_tick(runtime);
        }
    }
    if (atomic_load(&runtime->state) == SULFUR_RUNTIME_RUNNING) {
        sulfur_status end = sulfur_runtime_shutdown(runtime);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    return status;
}

sulfur_runtime_state sulfur_runtime_get_state(const sulfur_runtime *runtime)
{
    return runtime == NULL ? SULFUR_RUNTIME_STOPPED : atomic_load(&runtime->state);
}
