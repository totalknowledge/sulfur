#ifndef SULFUR_EVENT_H
#define SULFUR_EVENT_H

#include <sulfur/device.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_event_context sulfur_event_context;
typedef struct sulfur_event_cascade sulfur_event_cascade;
typedef struct sulfur_event_loop sulfur_event_loop;
typedef uint64_t sulfur_event_subscription;
typedef uint64_t sulfur_event_source;
typedef uint64_t sulfur_event_timer;
typedef uint64_t sulfur_event_endpoint;
typedef uint64_t sulfur_event_connection;

typedef enum sulfur_event_flow {
    SULFUR_EVENT_CONTINUE,
    SULFUR_EVENT_STOP,
} sulfur_event_flow;

typedef sulfur_status (*sulfur_event_copy_fn)(void *destination,
                                              const void *source, void *user);
typedef void (*sulfur_event_destroy_fn)(void *payload, void *user);

typedef struct sulfur_event_type {
    size_t size;
    sulfur_event_copy_fn copy;
    sulfur_event_destroy_fn destroy;
    void *user;
    size_t (*retained_size)(const void *payload, void *user);
} sulfur_event_type;

typedef sulfur_event_flow (*sulfur_event_handler_fn)(const void *payload,
                                                      void *user);

typedef struct sulfur_event_config {
    size_t queue_capacity;
    size_t dispatch_limit;
    size_t endpoint_limit, connection_limit, connected_payload_bytes, cascade_limit;
    bool once_per_timestamp, ordered_connected;
} sulfur_event_config;

sulfur_status sulfur_event_context_create(const sulfur_event_config *config,
                                           sulfur_event_context **context);
void sulfur_event_context_destroy(sulfur_event_context *context);
sulfur_status sulfur_event_on(sulfur_event_context *context,
                              const sulfur_event_type *type, int priority,
                              sulfur_event_handler_fn handler, void *user,
                              sulfur_event_subscription *subscription);
sulfur_status sulfur_event_once(sulfur_event_context *context,
                                const sulfur_event_type *type, int priority,
                                sulfur_event_handler_fn handler, void *user,
                                sulfur_event_subscription *subscription);
sulfur_status sulfur_event_off(sulfur_event_context *context,
                               sulfur_event_subscription subscription);
sulfur_status sulfur_event_emit(sulfur_event_context *context,
                                const sulfur_event_type *type,
                                const void *payload);
sulfur_status sulfur_event_enqueue(sulfur_event_context *context,
                                   const sulfur_event_type *type,
                                   const void *payload);
sulfur_status sulfur_event_dispatch(sulfur_event_context *context,
                                    size_t limit, size_t *dispatched);
sulfur_status sulfur_event_pending(sulfur_event_context *context,
                                   size_t *pending, size_t *capacity);

typedef enum sulfur_event_endpoint_direction {
    SULFUR_EVENT_INPUT,
    SULFUR_EVENT_OUTPUT,
} sulfur_event_endpoint_direction;

typedef struct sulfur_event_delivery {
    sulfur_event_connection connection;
    sulfur_event_endpoint source, destination;
    const sulfur_event_type *type;
    const void *payload;
    double timestamp;
} sulfur_event_delivery;

typedef sulfur_status (*sulfur_event_receive_fn)(const sulfur_event_delivery *event, void *owner);

typedef struct sulfur_event_endpoint_desc {
    const sulfur_event_type *type;
    sulfur_event_endpoint_direction direction;
    sulfur_event_receive_fn receive;
    void *owner;
} sulfur_event_endpoint_desc;

typedef struct sulfur_event_connection_info {
    sulfur_event_connection id;
    sulfur_event_endpoint source, destination;
    const sulfur_event_type *type;
} sulfur_event_connection_info;

sulfur_status sulfur_event_endpoint_add(sulfur_event_context *context,
    const sulfur_event_endpoint_desc *description, sulfur_event_endpoint *endpoint);
sulfur_status sulfur_event_endpoint_remove(sulfur_event_context *context, sulfur_event_endpoint endpoint);
sulfur_status sulfur_event_connect(sulfur_event_context *context, sulfur_event_endpoint source,
    sulfur_event_endpoint destination, sulfur_event_connection *connection);
sulfur_status sulfur_event_connect_new(sulfur_event_context *context, sulfur_event_endpoint source,
    sulfur_event_endpoint destination, sulfur_event_connection *connection);
sulfur_status sulfur_event_disconnect(sulfur_event_context *context, sulfur_event_connection connection);
sulfur_status sulfur_event_get_connection(sulfur_event_context *context, sulfur_event_connection connection,
    sulfur_event_connection_info *info);
sulfur_status sulfur_event_publish(sulfur_event_context *context, sulfur_event_endpoint source,
    double timestamp, const void *payload);
sulfur_status sulfur_event_send(sulfur_event_context *context, sulfur_event_endpoint destination,
    double timestamp, const void *payload);
sulfur_event_cascade *sulfur_event_capture_cascade(sulfur_event_context *context);
sulfur_event_cascade *sulfur_event_capture_pending_cascade(sulfur_event_context *context,
    double *timestamp, size_t *count);
void sulfur_event_release_cascade(sulfur_event_context *context, sulfur_event_cascade *cascade);
void sulfur_event_in_cascade(sulfur_event_context *context, sulfur_event_cascade *cascade,
                            void (*operation)(void *), void *user);

typedef uint64_t (*sulfur_event_clock_fn)(void *user);
typedef sulfur_status (*sulfur_event_source_prepare_fn)(void *user,
                                                        uint32_t *interest);
typedef sulfur_status (*sulfur_event_source_ready_fn)(void *user,
                                                      uint32_t readiness);
typedef void (*sulfur_event_source_cancel_fn)(void *user);
typedef void (*sulfur_event_timer_fn)(void *user);

enum {
    SULFUR_EVENT_READABLE = 1U,
    SULFUR_EVENT_WRITABLE = 2U,
    SULFUR_EVENT_ERROR = 4U,
};

typedef struct sulfur_event_loop_config {
    sulfur_event_clock_fn clock;
    void *clock_user;
} sulfur_event_loop_config;

sulfur_status sulfur_event_loop_create(sulfur_event_context *context,
                                        const sulfur_event_loop_config *config,
                                        sulfur_event_loop **loop);
void sulfur_event_loop_destroy(sulfur_event_loop *loop);
sulfur_status sulfur_event_loop_get_events(sulfur_event_loop *loop,
                                            sulfur_event_context **events);
bool sulfur_event_loop_is_owner_thread(const sulfur_event_loop *loop);
uint64_t sulfur_event_loop_now_ns(const sulfur_event_loop *loop);
/* File-descriptor sources are available on Linux. Windows loops dispatch Win32 messages. */
sulfur_status sulfur_event_loop_add_source(sulfur_event_loop *loop, int fd,
    uint32_t interest, sulfur_event_source_prepare_fn prepare,
    sulfur_event_source_ready_fn ready, sulfur_event_source_cancel_fn cancel,
    void *user, sulfur_event_source *source);
sulfur_status sulfur_event_loop_update_source(sulfur_event_loop *loop,
    sulfur_event_source source, uint32_t interest);
sulfur_status sulfur_event_loop_remove_source(sulfur_event_loop *loop,
    sulfur_event_source source);
sulfur_status sulfur_event_loop_poll(sulfur_event_loop *loop);
sulfur_status sulfur_event_loop_wait(sulfur_event_loop *loop);
sulfur_status sulfur_event_loop_wait_timeout(sulfur_event_loop *loop,
                                              uint64_t timeout_ns);
sulfur_status sulfur_event_loop_dispatch(sulfur_event_loop *loop,
                                          size_t limit, size_t *dispatched);
sulfur_status sulfur_event_loop_wake(sulfur_event_loop *loop);
sulfur_status sulfur_event_loop_stop(sulfur_event_loop *loop);
bool sulfur_event_loop_stopped(const sulfur_event_loop *loop);
sulfur_status sulfur_event_loop_after(sulfur_event_loop *loop, uint64_t delay_ns,
    sulfur_event_timer_fn callback, void *user, sulfur_event_timer *timer);
sulfur_status sulfur_event_loop_every(sulfur_event_loop *loop, uint64_t interval_ns,
    sulfur_event_timer_fn callback, void *user, sulfur_event_timer *timer);
sulfur_status sulfur_event_loop_cancel_timer(sulfur_event_loop *loop,
                                              sulfur_event_timer timer);
sulfur_status sulfur_event_loop_reschedule_timer(sulfur_event_loop *loop,
    sulfur_event_timer timer, uint64_t delay_ns);

#ifdef __cplusplus
}
#endif

#endif
