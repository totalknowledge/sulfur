#ifndef SULFUR_EVENT_INTERNAL_H
#define SULFUR_EVENT_INTERNAL_H

#include <sulfur/event.h>

#include <pthread.h>

typedef struct sulfur_event_registration {
    const sulfur_event_type *type;
    sulfur_event_handler_fn handler;
    void *user;
    sulfur_event_subscription id;
    int priority;
    bool once;
    bool active;
} sulfur_event_registration;

typedef struct sulfur_event_queued {
    struct sulfur_event_queued *next;
    const sulfur_event_type *type;
    void *payload;
} sulfur_event_queued;

struct sulfur_event_context {
    pthread_mutex_t mutex;
    sulfur_event_registration *registrations;
    size_t registration_count;
    size_t registration_capacity;
    sulfur_event_subscription next_subscription;
    sulfur_event_queued *head;
    sulfur_event_queued *tail;
    size_t pending;
    size_t queue_capacity;
    size_t dispatch_limit;
    int wake_fd;
};

#endif
