#include "event/event_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static bool valid_type(const sulfur_event_type *type, const void *payload)
{
    return type != NULL && (type->size == 0U || payload != NULL) &&
           (type->destroy == NULL || type->copy != NULL);
}

static void release_cascade(sulfur_event_context *context, sulfur_event_cascade *cascade)
{
    if (--cascade->references == 0) {
        context->retained_bytes -= sizeof(*cascade) + cascade->seen_capacity*sizeof(*cascade->seen);
        free(cascade->seen);
        free(cascade);
    }
}

static void release_queued(sulfur_event_context *context, sulfur_event_queued *entry)
{
    sulfur_event_connected_payload *shared = entry->connected;
    free(entry);
    if (shared != NULL && --shared->references == 0) {
        if (shared->type->destroy != NULL) {
            shared->type->destroy(shared->data, shared->type->user);
        }
        context->retained_bytes -= shared->bytes;
        release_cascade(context, shared->cascade);
        free(shared->data);
        free(shared);
    }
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
    created->next_endpoint = created->next_connection = 1;
    created->owner = pthread_self();
    created->endpoint_limit = config != NULL && config->endpoint_limit != 0 ? config->endpoint_limit : 4096;
    created->connection_limit = config != NULL && config->connection_limit != 0 ? config->connection_limit : 8192;
    created->retained_limit = config != NULL && config->connected_payload_bytes != 0
        ? config->connected_payload_bytes : 64U*1024*1024;
    created->cascade_limit = config != NULL && config->cascade_limit != 0 ? config->cascade_limit : 16384;
    created->once_per_timestamp = config != NULL && config->once_per_timestamp;
    created->ordered_connected = config != NULL && config->ordered_connected;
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
        if (entry->connected != NULL) {
            release_queued(context, entry);
        } else {
            if (entry->type->destroy != NULL) {
                entry->type->destroy(entry->payload, entry->type->user);
            }
            free(entry->payload);
            free(entry);
        }
        entry = next;
    }
    if (context->latest != NULL) {
        release_cascade(context, context->latest);
    }
    free(context->endpoints);
    free(context->connections);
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

static void append_queue(sulfur_event_context *context, sulfur_event_queued *head, sulfur_event_queued *tail, size_t count)
{
    if (context->ordered_connected && head->connected != NULL && context->tail != NULL &&
        context->tail->connected != NULL &&
        context->tail->connected->cascade->timestamp > head->connected->cascade->timestamp) {
        sulfur_event_queued **slot = &context->head;
        const double timestamp = head->connected->cascade->timestamp;
        while (*slot != NULL && ((*slot)->connected == NULL ||
            (*slot)->connected->cascade->timestamp <= timestamp)) slot = &(*slot)->next;
        tail->next = *slot;
        *slot = head;
    } else if (context->tail == NULL) {
        context->head = head;
        context->tail = tail;
    } else {
        context->tail->next = head;
        context->tail = tail;
    }
    context->pending += count;
    if (context->wake_fd >= 0) {
        const uint64_t signal = 1U;
        (void)write(context->wake_fd, &signal, sizeof(signal));
    }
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
    append_queue(context, entry, entry, 1);
    (void)pthread_mutex_unlock(&context->mutex);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_event_endpoint_record *find_endpoint(sulfur_event_context *context, sulfur_event_endpoint id)
{
    size_t first = 0, last = context->endpoint_count;
    while (first < last) {
        const size_t at = first+(last-first)/2;
        if (context->endpoints[at].id < id) {
            first = at+1;
        } else {
            last = at;
        }
    }
    return first < context->endpoint_count && context->endpoints[first].id == id ? &context->endpoints[first] : NULL;
}

static sulfur_event_connection_info *find_connection(sulfur_event_context *context, sulfur_event_connection id)
{
    size_t first = 0, last = context->connection_count;
    while (first < last) {
        const size_t at = first+(last-first)/2;
        if (context->connections[at].id < id) {
            first = at+1;
        } else {
            last = at;
        }
    }
    return first < context->connection_count && context->connections[first].id == id ? &context->connections[first] : NULL;
}

static sulfur_status grow_endpoints(void **storage, size_t *capacity, size_t count, size_t limit, size_t width)
{
    if (count >= limit || count >= SIZE_MAX/width) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (count == *capacity) {
        size_t next = count == 0 ? 8 : count + count/2 + 1;
        if (next < count || next > limit) {
            next = limit;
        }
        if (next > SIZE_MAX/width) {
            next = SIZE_MAX/width;
        }
        void *memory = realloc(*storage,next*width);
        if (memory == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        *storage = memory;
        *capacity = next;
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool connection_owner(const sulfur_event_context *context)
{
    return context != NULL && pthread_equal(context->owner,pthread_self());
}

sulfur_status sulfur_event_endpoint_add(sulfur_event_context *context,
    const sulfur_event_endpoint_desc *description, sulfur_event_endpoint *endpoint)
{
    if (!connection_owner(context) || description == NULL || endpoint == NULL || description->owner == NULL ||
        !valid_type(description->type,description) ||
        (description->type->copy != NULL && description->type->retained_size == NULL) ||
        (description->direction == SULFUR_EVENT_INPUT ? description->receive == NULL :
            description->direction != SULFUR_EVENT_OUTPUT || description->receive != NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (context->next_endpoint == UINT64_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    void *storage = context->endpoints;
    const sulfur_status status = grow_endpoints(&storage,&context->endpoint_capacity,context->endpoint_count,
        context->endpoint_limit,sizeof(*context->endpoints));
    if (status == SULFUR_STATUS_SUCCESS) {
        context->endpoints = storage;
        *endpoint = context->next_endpoint++;
        context->endpoints[context->endpoint_count++] = (sulfur_event_endpoint_record){*description,*endpoint};
    }
    return status;
}

sulfur_status sulfur_event_endpoint_remove(sulfur_event_context *context, sulfur_event_endpoint endpoint)
{
    if (!connection_owner(context)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_event_endpoint_record *record = find_endpoint(context,endpoint);
    if (record == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    --context->endpoint_count;
    memmove(record,record+1,(context->endpoint_count-(size_t)(record-context->endpoints))*sizeof(*record));
    size_t count = 0;
    for (size_t i = 0; i < context->connection_count; ++i) {
        const sulfur_event_connection_info current = context->connections[i];
        if (current.source != endpoint && current.destination != endpoint) {
            context->connections[count++] = current;
        }
    }
    context->connection_count = count;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status connect_endpoints(sulfur_event_context *context, sulfur_event_endpoint source,
    sulfur_event_endpoint destination, sulfur_event_connection *connection, bool unique)
{
    if (!connection_owner(context) || connection == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_event_endpoint_record *from = find_endpoint(context,source), *to = find_endpoint(context,destination);
    if (from == NULL || to == NULL || from->description.direction != SULFUR_EVENT_OUTPUT ||
        to->description.direction != SULFUR_EVENT_INPUT || from->description.type != to->description.type) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < context->connection_count; ++i) {
        const sulfur_event_connection_info *item = &context->connections[i];
        if (item->source == source && item->destination == destination) {
            if (unique) return SULFUR_STATUS_RESOURCE_BUSY;
            *connection = item->id;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    if (context->next_connection == UINT64_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    void *storage = context->connections;
    const sulfur_status status = grow_endpoints(&storage,&context->connection_capacity,context->connection_count,
        context->connection_limit,sizeof(*context->connections));
    if (status == SULFUR_STATUS_SUCCESS) {
        context->connections = storage;
        *connection = context->next_connection++;
        context->connections[context->connection_count++] =
            (sulfur_event_connection_info){*connection,source,destination,from->description.type};
    }
    return status;
}

sulfur_status sulfur_event_connect(sulfur_event_context *context, sulfur_event_endpoint source,
    sulfur_event_endpoint destination, sulfur_event_connection *connection)
{
    return connect_endpoints(context,source,destination,connection,false);
}

sulfur_status sulfur_event_connect_new(sulfur_event_context *context, sulfur_event_endpoint source,
    sulfur_event_endpoint destination, sulfur_event_connection *connection)
{
    return connect_endpoints(context,source,destination,connection,true);
}

sulfur_status sulfur_event_disconnect(sulfur_event_context *context, sulfur_event_connection connection)
{
    if (!connection_owner(context)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_event_connection_info *record = find_connection(context,connection);
    if (record == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    --context->connection_count;
    memmove(record,record+1,(context->connection_count-(size_t)(record-context->connections))*sizeof(*record));
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_event_get_connection(sulfur_event_context *context, sulfur_event_connection connection,
    sulfur_event_connection_info *info)
{
    if (!connection_owner(context) || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_event_connection_info *record = find_connection(context,connection);
    if (record == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *info = *record;
    return SULFUR_STATUS_SUCCESS;
}

static size_t seen_index(const uint64_t *seen, size_t capacity, uint64_t connection)
{
    size_t at = (size_t)((connection ^ (connection >> 32))*UINT64_C(11400714819323198485)) & (capacity-1);
    while (seen[at] != 0 && seen[at] != connection) {
        at = (at+1) & (capacity-1);
    }
    return at;
}

static sulfur_status deliver_connected(sulfur_event_context *context, const sulfur_event_queued *entry)
{
    const sulfur_event_connection_info *connection = find_connection(context, entry->connection);
    if (entry->connection != 0 && connection == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_event_endpoint_record *record = find_endpoint(context,entry->destination);
    if (record == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_event_connected_payload *shared = entry->connected;
    sulfur_event_cascade *cascade = shared->cascade;
    if (connection != NULL && context->once_per_timestamp && cascade->seen_capacity != 0 &&
        cascade->seen[seen_index(cascade->seen,cascade->seen_capacity,connection->id)] != 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (cascade->deliveries >= context->cascade_limit) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (connection != NULL && context->once_per_timestamp) {
        if (cascade->deliveries >= cascade->seen_capacity/2) {
            const size_t previous = cascade->seen_capacity;
            const size_t next = previous == 0 ? 16 : previous*2;
            if (next <= previous || next > SIZE_MAX/sizeof(*cascade->seen) ||
                next*sizeof(*cascade->seen) > context->retained_limit-context->retained_bytes) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            uint64_t *seen = calloc(next,sizeof(*seen));
            if (seen == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            for (size_t i = 0; i < previous; ++i) {
                const uint64_t id = cascade->seen[i];
                if (id != 0) {
                    seen[seen_index(seen,next,id)] = id;
                }
            }
            free(cascade->seen);
            cascade->seen = seen;
            cascade->seen_capacity = next;
            context->retained_bytes += (next-previous)*sizeof(*seen);
        }
        cascade->seen[seen_index(cascade->seen,cascade->seen_capacity,connection->id)] = connection->id;
    }
    ++cascade->deliveries;
    const sulfur_event_delivery delivery = {
        .connection = entry->connection, .source = connection != NULL ? connection->source : 0,
        .destination = entry->destination, .type = shared->type, .payload = shared->data,
        .timestamp = cascade->timestamp,
    };
    sulfur_event_cascade *previous = context->delivering;
    context->delivering = cascade;
    const sulfur_status status = record->description.receive(&delivery,record->description.owner);
    context->delivering = previous;
    return status;
}

sulfur_event_cascade *sulfur_event_capture_cascade(sulfur_event_context *context)
{
    if (!connection_owner(context) || context->delivering == NULL) return NULL;
    ++context->delivering->references;
    return context->delivering;
}

sulfur_event_cascade *sulfur_event_capture_pending_cascade(sulfur_event_context *context,
    double *timestamp,size_t *count)
{
    if (!connection_owner(context) || timestamp == NULL || count == NULL) return NULL;
    (void)pthread_mutex_lock(&context->mutex);
    const sulfur_event_queued *entry = context->head;
    sulfur_event_cascade *cascade = entry != NULL && entry->connected != NULL ? entry->connected->cascade : NULL;
    *count = 0;
    if (cascade != NULL) {
        ++cascade->references;
        *timestamp = cascade->timestamp;
        for (; entry != NULL && entry->connected != NULL && entry->connected->cascade == cascade; entry = entry->next)
            ++*count;
    }
    (void)pthread_mutex_unlock(&context->mutex);
    return cascade;
}

void sulfur_event_release_cascade(sulfur_event_context *context,sulfur_event_cascade *cascade)
{
    if (connection_owner(context) && cascade != NULL && cascade->owner == context)
        release_cascade(context,cascade);
}

void sulfur_event_in_cascade(sulfur_event_context *context,sulfur_event_cascade *cascade,
    void (*operation)(void *),void *user)
{
    if (!connection_owner(context) || operation == NULL || (cascade != NULL && cascade->owner != context)) return;
    sulfur_event_cascade *previous = context->delivering;
    if (cascade != NULL) {
        ++cascade->references;
        context->delivering = cascade;
    }
    operation(user);
    context->delivering = previous;
    if (cascade != NULL) release_cascade(context,cascade);
}

static sulfur_status enqueue_connected(sulfur_event_context *context, sulfur_event_endpoint id,
    sulfur_event_endpoint_direction direction, double timestamp, const void *data)
{
    if (!connection_owner(context) || !isfinite(timestamp)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_event_endpoint_record *record = find_endpoint(context,id);
    if (record == NULL || record->description.direction != direction || !valid_type(record->description.type,data)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (context->delivering != NULL) {
        timestamp = context->delivering->timestamp;
    } else if (context->once_per_timestamp && context->latest != NULL && timestamp < context->latest->timestamp) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const sulfur_event_type *type = record->description.type;
    size_t count = direction == SULFUR_EVENT_INPUT ? 1 : 0;
    for (size_t i = 0; direction == SULFUR_EVENT_OUTPUT && i < context->connection_count; ++i) {
        count += context->connections[i].source == id;
    }
    if (count == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    (void)pthread_mutex_lock(&context->mutex);
    const bool fits = count <= context->queue_capacity-context->pending;
    (void)pthread_mutex_unlock(&context->mutex);
    if (!fits) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }

    sulfur_event_cascade *cascade = context->delivering != NULL ? context->delivering : context->latest;
    const bool new_cascade = cascade == NULL || cascade->timestamp != timestamp;
    const size_t extra = type->retained_size != NULL ? type->retained_size(data,type->user) : 0;
    const size_t budget = context->retained_limit-context->retained_bytes;
    const size_t fixed = sizeof(sulfur_event_connected_payload) + (new_cascade ? sizeof(*cascade) : 0);
    if (budget < fixed || count > (budget-fixed)/sizeof(sulfur_event_queued)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t overhead = fixed+count*sizeof(sulfur_event_queued);
    if (type->size > budget-overhead || extra > budget-overhead-type->size) {
        return SULFUR_STATUS_INVALID_RANGE;
    }

    sulfur_event_connected_payload *shared = calloc(1,sizeof(*shared));
    if (shared == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (type->size != 0) {
        shared->data = calloc(1,type->size);
        if (shared->data == NULL) {
            free(shared);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        if (type->copy != NULL) {
            status = type->copy(shared->data,data,type->user);
        } else {
            memcpy(shared->data,data,type->size);
        }
    }
    sulfur_event_queued *head = NULL, *tail = NULL;
    size_t at = 0;
    for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < count; ++i) {
        sulfur_event_queued *entry = calloc(1,sizeof(*entry));
        if (entry == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
            break;
        }
        if (direction == SULFUR_EVENT_OUTPUT) {
            while (context->connections[at].source != id) {
                ++at;
            }
            entry->connection = context->connections[at].id;
            entry->destination = context->connections[at++].destination;
        } else {
            entry->destination = id;
        }
        entry->connected = shared;
        if (tail == NULL) {
            head = entry;
        } else {
            tail->next = entry;
        }
        tail = entry;
    }
    if (status == SULFUR_STATUS_SUCCESS && new_cascade) {
        cascade = calloc(1,sizeof(*cascade));
        if (cascade == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        } else {
            cascade->owner = context;
            cascade->timestamp = timestamp;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        (void)pthread_mutex_lock(&context->mutex);
        if (count > context->queue_capacity-context->pending) {
            status = SULFUR_STATUS_RESOURCE_BUSY;
        } else {
            if (new_cascade) {
                if (context->latest != NULL) {
                    release_cascade(context,context->latest);
                }
                context->latest = cascade;
                cascade->references = 1;
                context->retained_bytes += sizeof(*cascade);
            }
            shared->cascade = cascade;
            shared->type = type;
            shared->references = count;
            shared->bytes = overhead - (new_cascade ? sizeof(*cascade) : 0) + type->size + extra;
            context->retained_bytes += shared->bytes;
            ++cascade->references;
            append_queue(context,head,tail,count);
        }
        (void)pthread_mutex_unlock(&context->mutex);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        while (head != NULL) {
            sulfur_event_queued *next = head->next;
            free(head);
            head = next;
        }
        if (new_cascade && cascade != context->latest) {
            free(cascade);
        }
        if (type->destroy != NULL) {
            type->destroy(shared->data,type->user);
        }
        free(shared->data);
        free(shared);
    }
    return status;
}

sulfur_status sulfur_event_publish(sulfur_event_context *context, sulfur_event_endpoint source,
    double timestamp, const void *payload)
{
    return enqueue_connected(context,source,SULFUR_EVENT_OUTPUT,timestamp,payload);
}

sulfur_status sulfur_event_send(sulfur_event_context *context, sulfur_event_endpoint destination,
    double timestamp, const void *payload)
{
    return enqueue_connected(context,destination,SULFUR_EVENT_INPUT,timestamp,payload);
}

sulfur_status sulfur_event_dispatch(sulfur_event_context *context,
                                    size_t limit, size_t *dispatched)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const bool owner = connection_owner(context);
    if (owner && context->delivering != NULL) {
        return SULFUR_STATUS_RESOURCE_BUSY;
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
        if (entry->connected != NULL && !owner) {
            (void)pthread_mutex_unlock(&context->mutex);
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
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
        const sulfur_status result = batch->connected != NULL ? deliver_connected(context,batch) :
            sulfur_event_emit(context,batch->type,batch->payload);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = result;
        }
        if (batch->connected != NULL) {
            release_queued(context,batch);
        } else {
            if (batch->type->destroy != NULL) {
                batch->type->destroy(batch->payload,batch->type->user);
            }
            free(batch->payload);
            free(batch);
        }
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
