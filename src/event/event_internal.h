#ifndef SULFUR_EVENT_INTERNAL_H
#define SULFUR_EVENT_INTERNAL_H

#include <sulfur/event.h>

#include "platform/platform_internal.h"

typedef struct sulfur_event_registration {
    const sulfur_event_type *type;
    sulfur_event_handler_function handler;
    void *user;
    sulfur_event_subscription id;
    int priority;
    bool once;
    bool active;
} sulfur_event_registration;

struct sulfur_event_cascade {
    sulfur_event_context *owner;
    double timestamp;
    size_t references, deliveries, seen_capacity;
    uint64_t *seen;
};

typedef struct sulfur_event_connected_payload {
    sulfur_event_cascade *cascade;
    const sulfur_event_type *type;
    void *data;
    size_t bytes, references;
} sulfur_event_connected_payload;

typedef struct sulfur_event_endpoint_record {
    sulfur_event_endpoint_description description;
    sulfur_event_endpoint id;
} sulfur_event_endpoint_record;

#include <stdalign.h>
#include <stddef.h>

enum {
    SULFUR_EVENT_INLINE_BYTES = 256U,
};

typedef struct sulfur_event_queued {
    const sulfur_event_type *type;
    void *payload;
    sulfur_event_connected_payload *connected;
    sulfur_event_connection connection;
    sulfur_event_endpoint destination;
    alignas(max_align_t) unsigned char inline_payload[SULFUR_EVENT_INLINE_BYTES];
    bool is_inline;
} sulfur_event_queued;

struct sulfur_event_context {
    pthread_mutex_t mutex;
    sulfur_event_registration *registrations;
    size_t registration_count;
    size_t registration_capacity;
    sulfur_event_subscription next_subscription;
    sulfur_event_queued *queue;
    size_t queue_head;
    size_t queue_allocated;
    size_t pending;
    size_t queue_capacity;
    size_t dispatch_limit;
    sulfur_event_loop *loop;
    pthread_t owner;
    sulfur_event_endpoint_record *endpoints;
    sulfur_event_connection_information *connections;
    size_t endpoint_count, endpoint_capacity, endpoint_limit;
    size_t connection_count, connection_capacity, connection_limit;
    size_t retained_bytes, retained_limit, cascade_limit;
    uint64_t next_endpoint, next_connection;
    sulfur_event_cascade *latest, *delivering;
    bool once_per_timestamp, ordered_connected;
};

#ifdef _WIN32
void sulfur_event_loop_report_status(sulfur_event_loop *loop, sulfur_status status);
#endif

#endif
