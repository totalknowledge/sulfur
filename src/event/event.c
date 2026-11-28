#include "event/event_internal.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static bool valid_type(const sulfur_event_type *type, const void *payload)
{
    return type != NULL && (type->size == 0U || payload != NULL) &&
           (type->destroy == NULL || type->copy != NULL);
}

static int compare_registration(const void *left, const void *right)
{
    const sulfur_event_registration *a = left;
    const sulfur_event_registration *b = right;
    if (a->priority != b->priority) {
        return a->priority > b->priority ? -1 : 1;
    }
    return a->id < b->id ? -1 : a->id > b->id;
}

sulfur_status sulfur_event_context_create(const sulfur_event_config *config,
                                           sulfur_event_context **context)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *context = NULL;
    sulfur_event_context *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (pthread_mutex_init(&created->mutex, NULL) != 0) {
        free(created);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    created->queue_capacity = config != NULL && config->queue_capacity != 0U
        ? config->queue_capacity : 1024U;
    created->dispatch_limit = config != NULL && config->dispatch_limit != 0U
        ? config->dispatch_limit : 64U;
    created->next_subscription = 1U;
    created->wake_fd = -1;
    *context = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_event_context_destroy(sulfur_event_context *context)
{
    if (context == NULL) {
        return;
    }
    sulfur_event_queued *entry = context->head;
    while (entry != NULL) {
        sulfur_event_queued *next = entry->next;
        if (entry->type->destroy != NULL) {
            entry->type->destroy(entry->payload, entry->type->user);
        }
        free(entry->payload);
        free(entry);
        entry = next;
    }
    free(context->registrations);
    (void)pthread_mutex_destroy(&context->mutex);
    free(context);
}

static sulfur_status register_handler(sulfur_event_context *context,
    const sulfur_event_type *type, int priority, sulfur_event_handler_fn handler,
    void *user, bool once, sulfur_event_subscription *subscription)
{
    if (context == NULL || type == NULL || handler == NULL ||
        subscription == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    (void)pthread_mutex_lock(&context->mutex);
    if (context->next_subscription == UINT64_MAX) {
        (void)pthread_mutex_unlock(&context->mutex);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    size_t slot = context->registration_count;
    for (size_t i = 0U; i < context->registration_count; ++i) {
        if (!context->registrations[i].active) {
            slot = i;
            break;
        }
    }
    if (slot == context->registration_count &&
        context->registration_count == context->registration_capacity) {
        size_t capacity = context->registration_capacity == 0U
            ? 8U : context->registration_capacity * 2U;
        if (capacity < context->registration_capacity ||
            capacity > SIZE_MAX / sizeof(*context->registrations)) {
            (void)pthread_mutex_unlock(&context->mutex);
            return SULFUR_STATUS_INVALID_RANGE;
        }
        void *grown = realloc(context->registrations,
                              capacity * sizeof(*context->registrations));
        if (grown == NULL) {
            (void)pthread_mutex_unlock(&context->mutex);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        context->registrations = grown;
        context->registration_capacity = capacity;
    }
    sulfur_event_subscription id = context->next_subscription++;
    context->registrations[slot] = (sulfur_event_registration){
        .type = type, .handler = handler, .user = user, .id = id,
        .priority = priority, .once = once, .active = true,
    };
    if (slot == context->registration_count) {
        ++context->registration_count;
    }
    *subscription = id;
    (void)pthread_mutex_unlock(&context->mutex);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_event_on(sulfur_event_context *context,
                              const sulfur_event_type *type, int priority,
                              sulfur_event_handler_fn handler, void *user,
                              sulfur_event_subscription *subscription)
{
    return register_handler(context, type, priority, handler, user, false,
                            subscription);
}

sulfur_status sulfur_event_once(sulfur_event_context *context,
                                const sulfur_event_type *type, int priority,
                                sulfur_event_handler_fn handler, void *user,
                                sulfur_event_subscription *subscription)
{
    return register_handler(context, type, priority, handler, user, true,
                            subscription);
}

sulfur_status sulfur_event_off(sulfur_event_context *context,
                               sulfur_event_subscription subscription)
{
    if (context == NULL || subscription == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    (void)pthread_mutex_lock(&context->mutex);
    for (size_t i = 0U; i < context->registration_count; ++i) {
        if (context->registrations[i].active &&
            context->registrations[i].id == subscription) {
            context->registrations[i].active = false;
            (void)pthread_mutex_unlock(&context->mutex);
            return SULFUR_STATUS_SUCCESS;
        }
    }
    (void)pthread_mutex_unlock(&context->mutex);
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_event_emit(sulfur_event_context *context,
                                const sulfur_event_type *type,
                                const void *payload)
{
    if (context == NULL || !valid_type(type, payload)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    (void)pthread_mutex_lock(&context->mutex);
    size_t count = 0U;
    for (size_t i = 0U; i < context->registration_count; ++i) {
        if (context->registrations[i].active &&
            context->registrations[i].type == type) {
            ++count;
        }
    }
    sulfur_event_registration local[8];
    sulfur_event_registration *snapshot = count <= 8U ? local : NULL;
    if (count != 0U) {
        if (count > SIZE_MAX / sizeof(*snapshot)) {
            (void)pthread_mutex_unlock(&context->mutex);
            return SULFUR_STATUS_INVALID_RANGE;
        }
        if (count > 8U) {
            snapshot = malloc(count * sizeof(*snapshot));
            if (snapshot == NULL) {
                (void)pthread_mutex_unlock(&context->mutex);
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
        }
        size_t used = 0U;
        for (size_t i = 0U; i < context->registration_count; ++i) {
            if (context->registrations[i].active &&
                context->registrations[i].type == type) {
                snapshot[used++] = context->registrations[i];
            }
        }
    }
    (void)pthread_mutex_unlock(&context->mutex);
    if (count > 1U) {
        qsort(snapshot, count, sizeof(*snapshot), compare_registration);
    }
    for (size_t i = 0U; i < count; ++i) {
        bool active = false;
        (void)pthread_mutex_lock(&context->mutex);
        for (size_t j = 0U; j < context->registration_count; ++j) {
            if (context->registrations[j].active &&
                context->registrations[j].id == snapshot[i].id) {
                active = true;
                if (context->registrations[j].once) {
                    context->registrations[j].active = false;
                }
                break;
            }
        }
        (void)pthread_mutex_unlock(&context->mutex);
        if (active && snapshot[i].handler(payload, snapshot[i].user) ==
            SULFUR_EVENT_STOP) {
            break;
        }
    }
    if (snapshot != local) {
        free(snapshot);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_event_enqueue(sulfur_event_context *context,
                                   const sulfur_event_type *type,
                                   const void *payload)
{
    if (context == NULL || !valid_type(type, payload)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_event_queued *entry = calloc(1U, sizeof(*entry));
    if (entry == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    entry->type = type;
    if (type->size != 0U) {
        entry->payload = calloc(1U, type->size);
        if (entry->payload == NULL) {
            free(entry);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        if (type->copy != NULL) {
            sulfur_status status = type->copy(entry->payload, payload, type->user);
            if (status != SULFUR_STATUS_SUCCESS) {
                if (type->destroy != NULL) {
                    type->destroy(entry->payload, type->user);
                }
                free(entry->payload);
                free(entry);
                return status;
            }
        } else {
            memcpy(entry->payload, payload, type->size);
        }
    }
    (void)pthread_mutex_lock(&context->mutex);
    if (context->pending >= context->queue_capacity) {
        (void)pthread_mutex_unlock(&context->mutex);
        if (type->destroy != NULL) {
            type->destroy(entry->payload, type->user);
        }
        free(entry->payload);
        free(entry);
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (context->tail == NULL) {
        context->head = entry;
    } else {
        context->tail->next = entry;
    }
    context->tail = entry;
    ++context->pending;
    if (context->wake_fd >= 0) {
        uint64_t signal = 1U;
        (void)write(context->wake_fd, &signal, sizeof(signal));
    }
    (void)pthread_mutex_unlock(&context->mutex);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_event_dispatch(sulfur_event_context *context,
                                    size_t limit, size_t *dispatched)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (dispatched != NULL) {
        *dispatched = 0U;
    }
    if (limit == 0U) {
        limit = context->dispatch_limit;
    }
    (void)pthread_mutex_lock(&context->mutex);
    sulfur_event_queued *batch = context->head;
    sulfur_event_queued *last = NULL;
    size_t count = 0U;
    for (sulfur_event_queued *entry = batch; entry != NULL && count < limit;
         entry = entry->next) {
        last = entry;
        ++count;
    }
    if (last != NULL) {
        context->head = last->next;
        last->next = NULL;
        if (context->head == NULL) {
            context->tail = NULL;
        }
        context->pending -= count;
    }
    (void)pthread_mutex_unlock(&context->mutex);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    while (batch != NULL) {
        sulfur_event_queued *next = batch->next;
        sulfur_status result = sulfur_event_emit(context, batch->type,
                                                 batch->payload);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = result;
        }
        if (batch->type->destroy != NULL) {
            batch->type->destroy(batch->payload, batch->type->user);
        }
        free(batch->payload);
        free(batch);
        batch = next;
    }
    if (dispatched != NULL) {
        *dispatched = count;
    }
    return status;
}

sulfur_status sulfur_event_pending(sulfur_event_context *context,
                                   size_t *pending, size_t *capacity)
{
    if (context == NULL || pending == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    (void)pthread_mutex_lock(&context->mutex);
    *pending = context->pending;
    if (capacity != NULL) {
        *capacity = context->queue_capacity;
    }
    (void)pthread_mutex_unlock(&context->mutex);
    return SULFUR_STATUS_SUCCESS;
}
