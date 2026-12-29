#ifndef SULFUR_EMBED_RUNTIME_H
#define SULFUR_EMBED_RUNTIME_H

#include <sulfur/embed/binding.h>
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

/*
 * Sulfur Extensible Interface (SXI). One scope per origin and Embed context
 * or worker session. A local context keeps its first origin across scope
 * replacements. All calls run on the Runtime owner thread. Post external
 * completions through sulfur_event_enqueue or an Event Loop ready handler.
 * The runtime, immutable endpoint table, names and user data outlive the scope.
 * Authorization is evaluated at creation. Recreate the scope to change grants.
 * Context destruction also destroys its scope. Close before replacing a scene
 * or worker, removing the broker binding first for a sandbox.
 */
typedef struct sulfur_sxi_scope sulfur_sxi_scope;
typedef uint64_t sulfur_sxi_handle;

typedef enum sulfur_sxi_state {
    SULFUR_SXI_PENDING = 0,
    SULFUR_SXI_FULFILLED = 1,
    SULFUR_SXI_REJECTED = 2,
    SULFUR_SXI_CANCELLED = 3,
    SULFUR_SXI_TIMED_OUT = 4,
    SULFUR_SXI_CHANGED = 5,
} sulfur_sxi_state;

typedef struct sulfur_sxi_diagnostics {
    uint64_t coalesced, dropped, denied, timed_out, unhandled_rejections;
    size_t leaked_subscriptions, abandoned_requests;
    sulfur_status delivery_status;
} sulfur_sxi_diagnostics;

/* Leave both functions NULL for a signal. Otherwise start must initiate
 * nonblocking work and cancel must invalidate outstanding callbacks before
 * returning. The argument is borrowed until start returns. Complete once on
 * the owner thread, including synchronously from start if already available.
 * A failing start rejects the request with its status as the value. */
typedef struct sulfur_sxi_endpoint {
    const char *name;
    sulfur_status (*start)(sulfur_sxi_scope *scope, sulfur_sxi_handle request,
        const sulfur_embed_value *argument, void *user);
    void (*cancel)(sulfur_sxi_handle request, void *user);
    void *user;
} sulfur_sxi_endpoint;

typedef struct sulfur_sxi_configuration {
    const char *origin;
    const sulfur_sxi_endpoint *endpoints;
    size_t endpoint_count;
    size_t capacity; /* Maximum live tokens and script commands per tick. */
    uint64_t timeout_nanoseconds; /* Zero disables request deadlines. */
    bool (*authorize)(const char *origin, const char *endpoint, void *user);
    void (*diagnose)(const sulfur_sxi_diagnostics *changes, void *user);
    void *user;
    /* Choose a local context, or a sandbox policy and nonblocking submission
     * function. The latter copies the borrowed request before returning and
     * may return RESOURCE_BUSY to defer delivery to a later tick. */
    sulfur_embed_context *context;
    const sulfur_execution_policy *sandbox_policy;
    sulfur_status (*submit)(const sulfur_embed_request *request, void *user);
} sulfur_sxi_configuration;

/* A local context receives the typed sxi(commands) binding. For a sandbox,
 * register sulfur_sxi_sandbox_binding with the session broker (ARRAY -> ARRAY)
 * and export it through the worker's normal REGISTER_BINDINGS request.
 * Use the same policy for the worker, broker and scope. The policy must
 * grant "sxi" and each exposed endpoint as BINDING names. A nonzero policy
 * memory limit caps each payload at memory_bytes divided by capacity.
 * Commands are ["subscribe", name], ["request", name, argument],
 * ["cancel", token] or ["release", token]. Each result is a positive
 * token or a negative sulfur_status. Only the host can publish or settle.
 *
 * END_TICK starts queued requests, then calls sxi_receive once with an array
 * of {token, state, generation, value} in stable slot order. A signal sends
 * the latest write since subscription. Commands issued during delivery take
 * effect for subsequent batches. No nested delivery or stack suspension.
 * Map tokens to promises or futures outside Sulfur. Release subscription
 * tokens to unsubscribe and terminal requests after consuming their result.
 * Release returns RESOURCE_BUSY while a request is pending or its provider
 * still needs cancellation. Polling or releasing a delivered rejection
 * acknowledges it. Report unacknowledged rejections on discard or teardown.
 * Diagnostics are deltas at END_TICK and teardown.
 */
sulfur_status sulfur_sxi_scope_create(sulfur_runtime *runtime,
    const sulfur_sxi_configuration *configuration, sulfur_sxi_scope **scope);
sulfur_status sulfur_sxi_scope_destroy(sulfur_sxi_scope *scope);
sulfur_status sulfur_sxi_sandbox_binding(sulfur_sxi_scope *scope, sulfur_embed_binding *binding);
sulfur_status sulfur_sxi_subscribe(sulfur_sxi_scope *scope, const char *name, sulfur_sxi_handle *token);
/* The index selects an entry in the host's endpoint table. Values are
 * snapshotted on success. Poll returns an owned value to release. */
sulfur_status sulfur_sxi_publish(sulfur_sxi_scope *scope, size_t index, const sulfur_embed_value *value);
sulfur_status sulfur_sxi_request(sulfur_sxi_scope *scope, const char *name,
    const sulfur_embed_value *argument, sulfur_sxi_handle *request);
sulfur_status sulfur_sxi_complete(sulfur_sxi_scope *scope, sulfur_sxi_handle request,
    sulfur_sxi_state state, const sulfur_embed_value *value);
sulfur_status sulfur_sxi_cancel(sulfur_sxi_scope *scope, sulfur_sxi_handle request);
sulfur_status sulfur_sxi_poll(sulfur_sxi_scope *scope, sulfur_sxi_handle request,
    sulfur_sxi_state *state, sulfur_embed_value *value);
sulfur_status sulfur_sxi_release(sulfur_sxi_scope *scope, sulfur_sxi_handle token);

#ifdef __cplusplus
}
#endif

#endif
