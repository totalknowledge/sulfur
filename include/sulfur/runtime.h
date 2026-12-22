#ifndef SULFUR_RUNTIME_H
#define SULFUR_RUNTIME_H

#include <sulfur/event.h>

#include <stdatomic.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_runtime sulfur_runtime;
typedef uint64_t sulfur_runtime_phase;
typedef uint64_t sulfur_runtime_hook;

enum {
    SULFUR_RUNTIME_INITIALIZE = 1U,
    SULFUR_RUNTIME_STARTUP,
    SULFUR_RUNTIME_BEGIN_TICK,
    SULFUR_RUNTIME_POLL,
    SULFUR_RUNTIME_DISPATCH,
    SULFUR_RUNTIME_FIXED_UPDATE,
    SULFUR_RUNTIME_UPDATE,
    SULFUR_RUNTIME_PREPARE,
    SULFUR_RUNTIME_RENDER,
    SULFUR_RUNTIME_PRESENT,
    SULFUR_RUNTIME_END_TICK,
    SULFUR_RUNTIME_SHUTDOWN,
    SULFUR_RUNTIME_CLEANUP,
};

typedef enum sulfur_runtime_mode {
    SULFUR_RUNTIME_CONTINUOUS,
    SULFUR_RUNTIME_FIXED_RATE,
    SULFUR_RUNTIME_EVENT_DRIVEN,
    SULFUR_RUNTIME_MANUAL,
} sulfur_runtime_mode;

typedef enum sulfur_runtime_state {
    SULFUR_RUNTIME_CREATED,
    SULFUR_RUNTIME_INITIALIZING,
    SULFUR_RUNTIME_RUNNING,
    SULFUR_RUNTIME_STOPPING,
    SULFUR_RUNTIME_CLEANING_UP,
    SULFUR_RUNTIME_STOPPED,
} sulfur_runtime_state;

typedef struct sulfur_runtime_context {
    uint64_t delta_ns;
    uint64_t elapsed_ns;
    uint64_t fixed_delta_ns;
    uint64_t simulation_time_ns;
    uint64_t tick;
    uint64_t frame;
    double interpolation;
    sulfur_runtime_phase phase;
} sulfur_runtime_context;

typedef sulfur_status (*sulfur_runtime_hook_function)(sulfur_runtime *runtime,
    const sulfur_runtime_context *context, void *user);
typedef sulfur_status (*sulfur_runtime_pace_function)(void *user);

typedef struct sulfur_runtime_configuration {
    sulfur_runtime_mode mode;
    uint64_t fixed_delta_ns;
    uint64_t tick_interval_ns;
    uint64_t frame_interval_ns;
    uint64_t max_elapsed_ns;
    uint32_t max_fixed_updates;
    bool render_on_demand;
    sulfur_event_clock_function clock;
    void *clock_user;
    sulfur_runtime_pace_function external_pace;
    void *pace_user;
} sulfur_runtime_configuration;

sulfur_status sulfur_runtime_create(const sulfur_runtime_configuration *config,
                                     sulfur_runtime **runtime);
void sulfur_runtime_destroy(sulfur_runtime *runtime);
sulfur_status sulfur_runtime_get_events(sulfur_runtime *runtime,
                                         sulfur_event_context **events);
sulfur_status sulfur_runtime_get_event_loop(sulfur_runtime *runtime,
                                             sulfur_event_loop **loop);
sulfur_status sulfur_runtime_set_frame_rate_limit(sulfur_runtime *runtime, double frames_per_second);
sulfur_status sulfur_runtime_get_frame_rate_limit(const sulfur_runtime *runtime, double *frames_per_second);
sulfur_status sulfur_runtime_on(sulfur_runtime *runtime,
    const sulfur_event_type *type, int priority, sulfur_event_handler_function handler,
    void *user, sulfur_event_subscription *subscription);
sulfur_status sulfur_runtime_add_phase(sulfur_runtime *runtime,
    sulfur_runtime_phase after, sulfur_runtime_phase before,
    sulfur_runtime_phase *phase);
sulfur_status sulfur_runtime_hook_add(sulfur_runtime *runtime,
    sulfur_runtime_phase phase, int priority, sulfur_runtime_hook_function callback,
    void *user, sulfur_runtime_hook *hook);
sulfur_status sulfur_runtime_hook_remove(sulfur_runtime *runtime,
                                          sulfur_runtime_hook hook);
sulfur_status sulfur_runtime_hook_enable(sulfur_runtime *runtime,
                                          sulfur_runtime_hook hook, bool enabled);
sulfur_status sulfur_runtime_initialize(sulfur_runtime *runtime);
sulfur_status sulfur_runtime_tick(sulfur_runtime *runtime);
sulfur_status sulfur_runtime_run(sulfur_runtime *runtime);
sulfur_status sulfur_runtime_request_render(sulfur_runtime *runtime);
sulfur_status sulfur_runtime_request_stop(sulfur_runtime *runtime);
sulfur_status sulfur_runtime_shutdown(sulfur_runtime *runtime);
sulfur_runtime_state sulfur_runtime_get_state(const sulfur_runtime *runtime);

#ifdef __cplusplus
}
#endif

#endif
