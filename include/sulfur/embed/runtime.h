#ifndef SULFUR_EMBED_RUNTIME_H
#define SULFUR_EMBED_RUNTIME_H

#include <sulfur/embed.h>
#include <sulfur/runtime.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint64_t sulfur_embed_registration;

typedef sulfur_status (*sulfur_embed_event_convert_function)(const void *payload, void *user,
                                                        sulfur_embed_value *argument);
typedef void (*sulfur_embed_callback_error_function)(sulfur_status status,
    const sulfur_embed_diagnostic *diagnostic, void *user);

typedef struct sulfur_embed_callback {
    sulfur_embed_value function;
    sulfur_embed_callback_error_function error;
    void *user;
} sulfur_embed_callback;

sulfur_status sulfur_embed_event_on(sulfur_embed_context *context, sulfur_event_context *events,
    const sulfur_event_type *type, int priority, const sulfur_embed_callback *callback,
    sulfur_embed_event_convert_function convert, sulfur_embed_registration *registration);
sulfur_status sulfur_embed_event_send(sulfur_embed_context *context, sulfur_event_context *events,
    const sulfur_event_type *type, const sulfur_embed_value *payload, bool enqueue);
sulfur_status sulfur_embed_timer_add(sulfur_embed_context *context, sulfur_event_loop *loop,
    uint64_t delay_nanoseconds, bool repeating, const sulfur_embed_callback *callback,
    sulfur_embed_registration *registration);
sulfur_status sulfur_embed_hook_add(sulfur_embed_context *context, sulfur_runtime *runtime,
    sulfur_runtime_phase phase, int priority, const sulfur_embed_callback *callback,
    sulfur_embed_registration *registration);
sulfur_status sulfur_embed_jobs_add(sulfur_embed_context *context, sulfur_runtime *runtime,
    sulfur_runtime_phase phase, int priority, size_t limit, sulfur_embed_registration *registration);
sulfur_status sulfur_embed_registration_remove(sulfur_embed_context *context,
                                                sulfur_embed_registration registration);

#ifdef __cplusplus
}
#endif

#endif
