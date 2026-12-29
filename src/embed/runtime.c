#include "embed_internal.h"

#include <sulfur/embed/runtime.h>

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

typedef enum registration_kind {
    REGISTRATION_EVENT,
    REGISTRATION_TIMER,
    REGISTRATION_HOOK,
} registration_kind;

typedef struct registration {
    sulfur_embed_attachment attachment;
    sulfur_embed_context *context;
    sulfur_embed_callback callback;
    sulfur_embed_registration id;
    uint64_t source;
    registration_kind kind;
    union {
        sulfur_event_context *events;
        sulfur_event_loop *loop;
        sulfur_runtime *runtime;
    } source_owner;
    const sulfur_event_type *event_type;
    sulfur_embed_event_convert_function convert;
    size_t tasks;
    unsigned int dispatching;
    bool detached;
    bool repeating;
} registration;

static void free_registration(registration *entry)
{
    sulfur_embed_value_release(&entry->callback.function);
    free(entry);
}

static void detach(sulfur_embed_attachment *attachment)
{
    registration *entry = (registration *)attachment;
    if (entry->source != 0U) {
        switch (entry->kind) {
        case REGISTRATION_EVENT:
            (void)sulfur_event_off(entry->source_owner.events, entry->source);
            break;
        case REGISTRATION_TIMER:
            (void)sulfur_event_loop_cancel_timer(entry->source_owner.loop, entry->source);
            break;
        case REGISTRATION_HOOK:
            (void)sulfur_runtime_hook_remove(entry->source_owner.runtime, entry->source);
            break;
        }
    }
    entry->detached = true;
    if (entry->dispatching == 0U) {
        free_registration(entry);
    }
}

static sulfur_status new_registration(sulfur_embed_context *context,
    const sulfur_embed_callback *callback, sulfur_embed_registration *id, registration **entry)
{
    if (!sulfur_embed_context_is_owner(context) || id == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *id = 0U;
    if (!context->initialized || context->destroying) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (context->next_attachment == UINT64_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (callback != NULL) {
        const sulfur_embed_value *function = &callback->function;
        bool named = function->kind == SULFUR_EMBED_STRING && function->as.string.data != NULL &&
            function->as.string.size != 0U &&
            memchr(function->as.string.data, '\0', function->as.string.size) == NULL;
        bool callable = function->kind == SULFUR_EMBED_CALLABLE &&
            function->as.runtime_object.context == context;
        if (!named && !callable) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if ((context->adapter->capabilities & SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_CALL)) == 0U) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
    }
    registration *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (callback != NULL) {
        created->callback.error = callback->error;
        created->callback.user = callback->user;
        sulfur_embed_value function = callback->function;
        if (function.kind == SULFUR_EMBED_STRING) {
            function.owner = NULL;
        }
        sulfur_status status = sulfur_embed_value_retain(&function, &created->callback.function);
        if (status != SULFUR_STATUS_SUCCESS) {
            free(created);
            return status;
        }
    }
    created->attachment.detach = detach;
    created->context = context;
    created->id = ++context->next_attachment;
    *entry = created;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status finish_registration(registration *entry, sulfur_status status,
                                          sulfur_embed_registration *id)
{
    if (status != SULFUR_STATUS_SUCCESS) {
        free_registration(entry);
        return status;
    }
    entry->attachment.next = entry->context->attachments;
    entry->context->attachments = &entry->attachment;
    *id = entry->id;
    return SULFUR_STATUS_SUCCESS;
}

static void finish_dispatch(registration *entry, sulfur_status status)
{
    sulfur_embed_context *context = entry->context;
    if (status != SULFUR_STATUS_SUCCESS && entry->callback.error != NULL) {
        entry->callback.error(status, sulfur_embed_last_diagnostic(context), entry->callback.user);
    }
    --context->dispatch_depth;
    if (--entry->dispatching == 0U && entry->detached) {
        free_registration(entry);
    }
}

static sulfur_status invoke(registration *entry, const sulfur_embed_value *args,
                             size_t count, sulfur_embed_value *result)
{
    const sulfur_embed_value *function = &entry->callback.function;
    bool named = function->kind == SULFUR_EMBED_STRING;
    const sulfur_embed_request request = {
        .operation = SULFUR_EMBED_CALL,
        .as.call = {
            .name = named ? function->as.string.data : NULL, .callable = named ? NULL : function,
            .arguments = args, .count = count,
        },
    };
    return sulfur_embed_execute(entry->context, &request, result);
}

static sulfur_event_flow event_received(const void *payload, void *user)
{
    registration *entry = user;
    if (!sulfur_embed_context_is_owner(entry->context)) {
        return SULFUR_EVENT_CONTINUE;
    }
    ++entry->dispatching;
    ++entry->context->dispatch_depth;
    sulfur_embed_value argument = {
        .kind = SULFUR_EMBED_BYTES, .as.bytes = {payload, entry->event_type->size},
    };
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (entry->convert != NULL) {
        argument = (sulfur_embed_value){0};
        status = entry->convert(payload, entry->callback.user, &argument);
    }
    sulfur_embed_value result = {0};
    if (status == SULFUR_STATUS_SUCCESS && !entry->detached) {
        status = invoke(entry, &argument, 1U, &result);
    }
    bool stop = status == SULFUR_STATUS_SUCCESS && result.kind == SULFUR_EMBED_BOOL && result.as.boolean;
    sulfur_embed_value_release(&argument);
    sulfur_embed_value_release(&result);
    finish_dispatch(entry, status);
    return stop ? SULFUR_EVENT_STOP : SULFUR_EVENT_CONTINUE;
}

sulfur_status sulfur_embed_event_on(sulfur_embed_context *context, sulfur_event_context *events,
    const sulfur_event_type *type, int priority, const sulfur_embed_callback *callback,
    sulfur_embed_event_convert_function convert, sulfur_embed_registration *id)
{
    if (callback == NULL || events == NULL || type == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    registration *entry = NULL;
    sulfur_status status = new_registration(context, callback, id, &entry);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    entry->kind = REGISTRATION_EVENT;
    entry->source_owner.events = events;
    entry->event_type = type;
    entry->convert = convert;
    status = sulfur_event_on(events, type, priority, event_received, entry, &entry->source);
    return finish_registration(entry, status, id);
}

sulfur_status sulfur_embed_event_send(sulfur_embed_context *context, sulfur_event_context *events,
    const sulfur_event_type *type, const sulfur_embed_value *payload, bool enqueue)
{
    if (!sulfur_embed_context_is_owner(context) || type == NULL ||
        (type->size != 0U && (payload == NULL || payload->kind != SULFUR_EMBED_BYTES ||
         payload->as.bytes.size != type->size || payload->as.bytes.data == NULL))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const void *data = type->size == 0U ? NULL : payload->as.bytes.data;
    return enqueue ? sulfur_event_enqueue(events, type, data) : sulfur_event_emit(events, type, data);
}

static void timer_elapsed(void *user)
{
    registration *entry = user;
    ++entry->dispatching;
    ++entry->context->dispatch_depth;
    if (!entry->repeating) {
        entry->source = 0U;
    }
    sulfur_status status = invoke(entry, NULL, 0U, NULL);
    if (entry->source == 0U && !entry->detached) {
        (void)sulfur_embed_registration_remove(entry->context, entry->id);
    }
    finish_dispatch(entry, status);
}

sulfur_status sulfur_embed_timer_add(sulfur_embed_context *context, sulfur_event_loop *loop,
    uint64_t delay_ns, bool repeating, const sulfur_embed_callback *callback,
    sulfur_embed_registration *id)
{
    if (callback == NULL || !sulfur_event_loop_is_owner_thread(loop)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    registration *entry = NULL;
    sulfur_status status = new_registration(context, callback, id, &entry);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    entry->kind = REGISTRATION_TIMER;
    entry->source_owner.loop = loop;
    entry->repeating = repeating;
    status = repeating ? sulfur_event_loop_every(loop, delay_ns, timer_elapsed, entry, &entry->source)
                       : sulfur_event_loop_after(loop, delay_ns, timer_elapsed, entry, &entry->source);
    return finish_registration(entry, status, id);
}

static sulfur_status phase_started(sulfur_runtime *runtime,
    const sulfur_runtime_context *tick, void *user)
{
    (void)runtime;
    registration *entry = user;
    ++entry->dispatching;
    ++entry->context->dispatch_depth;
    sulfur_status status;
    if (entry->callback.function.kind == SULFUR_EMBED_NULL) {
        const sulfur_embed_request request = {
            .operation = SULFUR_EMBED_PROCESS_TASKS, .as.tasks.limit = entry->tasks,
        };
        status = sulfur_embed_execute(entry->context, &request, NULL);
    } else {
        const sulfur_embed_pair fields[] = {
            {"phase", 5U, {.kind = SULFUR_EMBED_U64, .as.u64 = tick->phase}},
            {"tick", 4U, {.kind = SULFUR_EMBED_U64, .as.u64 = tick->tick}},
            {"delta_ns", 8U, {.kind = SULFUR_EMBED_U64, .as.u64 = tick->delta_ns}},
            {"frame", 5U, {.kind = SULFUR_EMBED_U64, .as.u64 = tick->frame}},
        };
        const sulfur_embed_value argument = {.kind = SULFUR_EMBED_MAP, .as.map = {fields, 4U}};
        status = invoke(entry, &argument, 1U, NULL);
    }
    finish_dispatch(entry, status);
    return status;
}

static sulfur_status add_hook(sulfur_embed_context *context, sulfur_runtime *runtime,
    sulfur_runtime_phase phase, int priority, const sulfur_embed_callback *callback,
    size_t limit, sulfur_embed_registration *id)
{
    if (runtime == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_event_loop *loop = NULL;
    sulfur_status status = sulfur_runtime_get_event_loop(runtime, &loop);
    if (status != SULFUR_STATUS_SUCCESS || !sulfur_event_loop_is_owner_thread(loop)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    registration *entry = NULL;
    status = new_registration(context, callback, id, &entry);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    entry->kind = REGISTRATION_HOOK;
    entry->source_owner.runtime = runtime;
    entry->tasks = limit;
    status = sulfur_runtime_hook_add(runtime, phase, priority, phase_started, entry, &entry->source);
    return finish_registration(entry, status, id);
}

sulfur_status sulfur_embed_hook_add(sulfur_embed_context *context, sulfur_runtime *runtime,
    sulfur_runtime_phase phase, int priority, const sulfur_embed_callback *callback,
    sulfur_embed_registration *id)
{
    return callback == NULL ? SULFUR_STATUS_INVALID_ARGUMENT :
        add_hook(context, runtime, phase, priority, callback, 0U, id);
}

sulfur_status sulfur_embed_jobs_add(sulfur_embed_context *context, sulfur_runtime *runtime,
    sulfur_runtime_phase phase, int priority, size_t limit, sulfur_embed_registration *id)
{
    if (!sulfur_embed_context_is_owner(context)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if ((context->adapter->capabilities & SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_PROCESS_TASKS)) == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    return add_hook(context, runtime, phase, priority, NULL, limit, id);
}

sulfur_status sulfur_embed_registration_remove(sulfur_embed_context *context, sulfur_embed_registration id)
{
    if (!sulfur_embed_context_is_owner(context) || id == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_embed_attachment **link = &context->attachments;
    while (*link != NULL) {
        if ((*link)->detach != detach) {
            link = &(*link)->next;
            continue;
        }
        registration *entry = (registration *)*link;
        if (entry->id == id) {
            *link = entry->attachment.next;
            detach(&entry->attachment);
            return SULFUR_STATUS_SUCCESS;
        }
        link = &entry->attachment.next;
    }
    return SULFUR_STATUS_INVALID_RANGE;
}

typedef struct sxi_signal {
    sulfur_embed_value value;
    uint64_t generation;
    bool allowed, dirty;
} sxi_signal;

typedef struct sxi_slot {
    sulfur_sxi_scope *scope;
    sulfur_sxi_handle token;
    size_t endpoint;
    uint64_t generation;
    sulfur_sxi_state state;
    sulfur_embed_value value;
    sulfur_event_timer timer;
    bool started, delivered, observed;
    sulfur_embed_pair fields[4];
} sxi_slot;

struct sulfur_sxi_scope {
    sulfur_embed_attachment attachment;
    sulfur_sxi_configuration config;
    sulfur_runtime *runtime;
    sulfur_runtime_hook hook;
    sulfur_event_loop *loop;
    sulfur_embed_value_limits limits, payload_limits;
    sxi_signal *signals;
    sxi_slot *slots;
    sulfur_embed_value *batch;
    sulfur_sxi_diagnostics diagnostics;
    size_t commands;
    bool flushing, servicing, closing, wake_pending, retry;
};

static bool sxi_owner(const sulfur_sxi_scope *scope)
{
    return scope != NULL && sulfur_event_loop_is_owner_thread(scope->loop) && !scope->closing;
}

static sulfur_status sxi_wake(sulfur_sxi_scope *scope)
{
    if (scope->wake_pending || scope->servicing) {
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_status status = sulfur_event_loop_wake(scope->loop);
    scope->wake_pending = status == SULFUR_STATUS_SUCCESS;
    return status;
}

static sulfur_status sxi_snapshot(sulfur_sxi_scope *scope, const sulfur_embed_value *value,
    sulfur_embed_value *snapshot)
{
    size_t bytes = 0;
    sulfur_status status = sulfur_embed_value_encode_with_limits(value, &scope->payload_limits, NULL, 0, &bytes);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (value->kind < SULFUR_EMBED_STRING) {
        *snapshot = *value;
        snapshot->owner = NULL;
        return SULFUR_STATUS_SUCCESS;
    }
    if (value->kind <= SULFUR_EMBED_BYTES) {
        sulfur_embed_value borrowed = *value;
        borrowed.owner = NULL;
        return sulfur_embed_value_retain_with_limits(&borrowed, &scope->payload_limits, snapshot);
    }
    void *encoded = malloc(bytes);
    if (encoded == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    status = sulfur_embed_value_encode_with_limits(value, &scope->payload_limits, encoded, bytes, &bytes);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_embed_value_decode_with_limits(encoded, bytes, &scope->payload_limits, snapshot);
    }
    free(encoded);
    return status;
}

static sxi_slot *sxi_find(sulfur_sxi_scope *scope, sulfur_sxi_handle token)
{
    for (size_t i = 0; i < scope->config.capacity; ++i) {
        if (scope->slots[i].token == token) {
            return &scope->slots[i];
        }
    }
    return NULL;
}

static void sxi_timeout(void *user)
{
    sxi_slot *slot = user;
    slot->timer = 0;
    if (slot->state == SULFUR_SXI_PENDING) {
        slot->state = SULFUR_SXI_TIMED_OUT;
        ++slot->scope->diagnostics.timed_out;
        slot->scope->wake_pending = true;
    }
}

static sulfur_status sxi_reserve(sulfur_sxi_scope *scope, const char *name, size_t length,
    const sulfur_embed_value *argument, sulfur_sxi_handle *out)
{
    if (!sxi_owner(scope) || name == NULL || length == 0 || out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = 0;
    if (scope->servicing) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    const sulfur_sxi_configuration *config = &scope->config;
    size_t index = 0;
    while (index < config->endpoint_count) {
        const char *candidate = config->endpoints[index].name;
        if (strlen(candidate) == length && memcmp(candidate, name, length) == 0) {
            break;
        }
        ++index;
    }
    if (index == config->endpoint_count || !scope->signals[index].allowed ||
        (config->endpoints[index].start == NULL) != (argument == NULL)) {
        ++scope->diagnostics.denied;
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sxi_slot *slot = sxi_find(scope, 0);
    if (slot == NULL) {
        ++scope->diagnostics.dropped;
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    static _Atomic uint64_t next_token = 1;
    uint64_t token = atomic_load(&next_token);
    do {
        if (token == UINT64_MAX) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    } while (!atomic_compare_exchange_weak(&next_token, &token, token + 1));
    if (argument != NULL) {
        sulfur_status status = sxi_snapshot(scope, argument, &slot->value);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sxi_wake(scope);
        }
        if (status == SULFUR_STATUS_SUCCESS && config->timeout_nanoseconds != 0) {
            status = sulfur_event_loop_after(scope->loop, config->timeout_nanoseconds,
                sxi_timeout, slot, &slot->timer);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            sulfur_embed_value_release(&slot->value);
            ++scope->diagnostics.dropped;
            return status;
        }
    }
    slot->scope = scope;
    slot->endpoint = index;
    slot->state = argument == NULL ? SULFUR_SXI_CHANGED : SULFUR_SXI_PENDING;
    slot->generation = argument == NULL ? scope->signals[index].generation : 0;
    slot->token = token;
    *out = token;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_sxi_subscribe(sulfur_sxi_scope *scope, const char *name, sulfur_sxi_handle *token)
{
    return sxi_reserve(scope, name, name == NULL ? 0 : strlen(name), NULL, token);
}

sulfur_status sulfur_sxi_request(sulfur_sxi_scope *scope, const char *name,
    const sulfur_embed_value *argument, sulfur_sxi_handle *request)
{
    if (argument == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sxi_reserve(scope, name, name == NULL ? 0 : strlen(name), argument, request);
}

sulfur_status sulfur_sxi_publish(sulfur_sxi_scope *scope, size_t index, const sulfur_embed_value *value)
{
    if (!sxi_owner(scope) || index >= scope->config.endpoint_count || value == NULL ||
        scope->config.endpoints[index].start != NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sxi_signal *signal = &scope->signals[index];
    if (!signal->allowed) {
        ++scope->diagnostics.denied;
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (signal->generation == UINT64_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_embed_value copy = {0};
    sulfur_status status = sxi_snapshot(scope, value, &copy);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sxi_wake(scope);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_embed_value_release(&copy);
        ++scope->diagnostics.dropped;
        return status;
    }
    if (signal->dirty) {
        ++scope->diagnostics.coalesced;
    }
    sulfur_embed_value_release(&signal->value);
    signal->value = copy;
    signal->dirty = true;
    ++signal->generation;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status sxi_disarm(sulfur_sxi_scope *scope, sxi_slot *slot)
{
    if (slot->timer == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_event_timer timer = slot->timer;
    slot->timer = 0;
    return sulfur_event_loop_cancel_timer(scope->loop, timer);
}

sulfur_status sulfur_sxi_complete(sulfur_sxi_scope *scope, sulfur_sxi_handle request,
    sulfur_sxi_state state, const sulfur_embed_value *value)
{
    if (!sxi_owner(scope) || request == 0 || value == NULL ||
        (state != SULFUR_SXI_FULFILLED && state != SULFUR_SXI_REJECTED)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sxi_slot *slot = sxi_find(scope, request);
    if (slot == NULL || slot->state != SULFUR_SXI_PENDING || !slot->started) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_status status = sxi_snapshot(scope, value, &slot->value);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sxi_wake(scope);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_embed_value_release(&slot->value);
        ++scope->diagnostics.dropped;
        return status;
    }
    slot->state = state;
    return sxi_disarm(scope, slot);
}

sulfur_status sulfur_sxi_cancel(sulfur_sxi_scope *scope, sulfur_sxi_handle request)
{
    if (!sxi_owner(scope) || request == 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sxi_slot *slot = sxi_find(scope, request);
    if (slot == NULL || slot->state != SULFUR_SXI_PENDING) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (scope->servicing) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_status status = sxi_wake(scope);
    if (status == SULFUR_STATUS_SUCCESS) {
        slot->state = SULFUR_SXI_CANCELLED;
        status = sxi_disarm(scope, slot);
    }
    return status;
}

sulfur_status sulfur_sxi_poll(sulfur_sxi_scope *scope, sulfur_sxi_handle request,
    sulfur_sxi_state *state, sulfur_embed_value *value)
{
    if (!sxi_owner(scope) || request == 0 || state == NULL || value == NULL || value->owner != NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sxi_slot *slot = sxi_find(scope, request);
    if (slot == NULL || slot->state == SULFUR_SXI_CHANGED) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *state = slot->state;
    if (*state == SULFUR_SXI_FULFILLED || *state == SULFUR_SXI_REJECTED) {
        const sulfur_status status = sulfur_embed_value_retain(&slot->value, value);
        slot->observed |= status == SULFUR_STATUS_SUCCESS;
        return status;
    }
    *value = (sulfur_embed_value){0};
    return SULFUR_STATUS_SUCCESS;
}

static void sxi_clear(sulfur_sxi_scope *scope, sxi_slot *slot)
{
    if (slot->state == SULFUR_SXI_REJECTED && !slot->observed &&
        (scope->closing || !slot->delivered) && slot->fields[0].value.as.u64 != slot->token) {
        ++scope->diagnostics.unhandled_rejections;
    }
    sulfur_embed_value_release(&slot->value);
    slot->token = 0;
    slot->started = slot->delivered = slot->observed = false;
}

sulfur_status sulfur_sxi_release(sulfur_sxi_scope *scope, sulfur_sxi_handle token)
{
    if (!sxi_owner(scope) || token == 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sxi_slot *slot = sxi_find(scope, token);
    if (slot == NULL) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (scope->servicing || slot->state == SULFUR_SXI_PENDING ||
        (slot->started && (slot->state == SULFUR_SXI_CANCELLED || slot->state == SULFUR_SXI_TIMED_OUT))) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sxi_clear(scope, slot);
    return SULFUR_STATUS_SUCCESS;
}

static bool sxi_word(const sulfur_embed_value *value, const char *word)
{
    return value->kind == SULFUR_EMBED_STRING && value->as.string.data != NULL &&
        value->as.string.size == strlen(word) && memcmp(value->as.string.data, word, strlen(word)) == 0;
}

static sulfur_status sxi_command(sulfur_sxi_scope *scope, const sulfur_embed_value *command,
    sulfur_sxi_handle *token)
{
    if (command->kind != SULFUR_EMBED_ARRAY || command->as.array.items == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_embed_value *items = command->as.array.items;
    const size_t count = command->as.array.count;
    if ((count == 2 && sxi_word(items, "subscribe")) || (count == 3 && sxi_word(items, "request"))) {
        if (items[1].kind != SULFUR_EMBED_STRING) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        return sxi_reserve(scope, items[1].as.string.data, items[1].as.string.size,
            count == 3 ? &items[2] : NULL, token);
    }
    if (count == 2 && sulfur_embed_value_to_u64(&items[1], token) == SULFUR_STATUS_SUCCESS) {
        if (sxi_word(items, "cancel")) {
            return sulfur_sxi_cancel(scope, *token);
        }
        if (sxi_word(items, "release")) {
            return sulfur_sxi_release(scope, *token);
        }
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

static void sxi_detach(sulfur_embed_attachment *attachment);

static sulfur_sxi_scope *sxi_context_scope(sulfur_embed_context *context)
{
    for (sulfur_embed_attachment *entry = context->attachments; entry != NULL; entry = entry->next) {
        if (entry->detach == sxi_detach) {
            return (sulfur_sxi_scope *)entry;
        }
    }
    return NULL;
}

static sulfur_status sxi_commands(sulfur_embed_context *context, void *object,
    const sulfur_embed_value *arguments, size_t count, sulfur_embed_value *result,
    sulfur_embed_diagnostic *diagnostic, void *user)
{
    (void)object;
    (void)diagnostic;
    if (context != NULL && !sulfur_embed_context_is_owner(context)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_sxi_scope *scope = context == NULL ? user : sxi_context_scope(context);
    if (!sxi_owner(scope) || count != 1 || arguments == NULL || arguments->kind != SULFUR_EMBED_ARRAY ||
        arguments->as.array.items == NULL || arguments->as.array.count == 0 || result == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t length = arguments->as.array.count;
    if (length > scope->config.capacity - scope->commands) {
        ++scope->diagnostics.dropped;
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    scope->commands += length;
    sulfur_embed_value *items = calloc(length, sizeof(*items));
    if (items == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_embed_value reply = {.kind = SULFUR_EMBED_ARRAY, .as.array = {items, length}};
    sulfur_status status = sulfur_embed_value_own(&reply, free, items);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(items);
        return status;
    }
    for (size_t i = 0; i < length; ++i) {
        sulfur_sxi_handle token = 0;
        status = sxi_command(scope, &arguments->as.array.items[i], &token);
        items[i] = status == SULFUR_STATUS_SUCCESS ?
            (sulfur_embed_value){.kind = SULFUR_EMBED_U64, .as.u64 = token} :
            (sulfur_embed_value){.kind = SULFUR_EMBED_I64, .as.i64 = -(int64_t)status};
    }
    *result = reply;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_sxi_sandbox_binding(sulfur_sxi_scope *scope, sulfur_embed_binding *binding)
{
    if (!sxi_owner(scope) || scope->config.context != NULL || binding == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *binding = (sulfur_embed_binding){.kind = SULFUR_EMBED_BIND_FUNCTION, .name = "sxi",
        .as.function = {sxi_commands, scope}};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status sxi_service(sulfur_sxi_scope *scope, sxi_slot *slot)
{
    const sulfur_sxi_endpoint *endpoint = &scope->config.endpoints[slot->endpoint];
    if (slot->state == SULFUR_SXI_PENDING && !slot->started) {
        sulfur_embed_value argument = slot->value;
        slot->value = (sulfur_embed_value){0};
        slot->started = true;
        const sulfur_status status = endpoint->start(scope, slot->token, &argument, endpoint->user);
        sulfur_embed_value_release(&argument);
        if (status != SULFUR_STATUS_SUCCESS) {
            if (slot->state != SULFUR_SXI_PENDING) {
                return status;
            }
            slot->state = SULFUR_SXI_REJECTED;
            slot->value = (sulfur_embed_value){.kind = SULFUR_EMBED_I64, .as.i64 = status};
            return sxi_disarm(scope, slot);
        }
    } else if (slot->state == SULFUR_SXI_CANCELLED || slot->state == SULFUR_SXI_TIMED_OUT) {
        if (slot->started) {
            slot->started = false;
            endpoint->cancel(slot->token, endpoint->user);
        }
        sulfur_embed_value_release(&slot->value);
    }
    return SULFUR_STATUS_SUCCESS;
}

static void sxi_report(sulfur_sxi_scope *scope)
{
    const sulfur_sxi_diagnostics changes = scope->diagnostics;
    scope->diagnostics = (sulfur_sxi_diagnostics){0};
    if (scope->config.diagnose != NULL && (changes.coalesced || changes.dropped || changes.denied ||
        changes.timed_out || changes.unhandled_rejections || changes.leaked_subscriptions ||
        changes.abandoned_requests || changes.delivery_status != SULFUR_STATUS_SUCCESS)) {
        scope->config.diagnose(&changes, scope->config.user);
    }
}

static sulfur_status sxi_deliver(sulfur_sxi_scope *scope)
{
    size_t count = 0;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0; i < scope->config.capacity; ++i) {
        sxi_slot *slot = &scope->slots[i];
        if (slot->token == 0 || slot->state == SULFUR_SXI_PENDING || slot->delivered) {
            continue;
        }
        const bool change = slot->state == SULFUR_SXI_CHANGED;
        const sxi_signal *signal = &scope->signals[slot->endpoint];
        if (change && slot->generation == signal->generation) {
            continue;
        }
        sulfur_embed_pair *fields = slot->fields;
        fields[0] = (sulfur_embed_pair){"token", 5, {.kind = SULFUR_EMBED_U64, .as.u64 = slot->token}};
        fields[1] = (sulfur_embed_pair){"state", 5, {.kind = SULFUR_EMBED_U64, .as.u64 = slot->state}};
        fields[2] = (sulfur_embed_pair){"generation", 10,
            {.kind = SULFUR_EMBED_U64, .as.u64 = change ? signal->generation : 1}};
        fields[3] = (sulfur_embed_pair){"value", 5, {0}};
        const sulfur_embed_value *value = change ? &signal->value : &slot->value;
        if (value->owner == NULL) {
            fields[3].value = *value;
        } else {
            status = sulfur_embed_value_retain(value, &fields[3].value);
            if (status != SULFUR_STATUS_SUCCESS) {
                fields[0].value.as.u64 = 0;
                break;
            }
        }
        scope->batch[count++] = (sulfur_embed_value){.kind = SULFUR_EMBED_MAP, .as.map = {fields, 4}};
    }
    for (size_t i = 0; i < scope->config.endpoint_count; ++i) {
        scope->signals[i].dirty = false;
    }
    const sulfur_embed_value batch = {.kind = SULFUR_EMBED_ARRAY, .as.array = {scope->batch, count}};
    sulfur_embed_context *context = scope->config.context;
    if (count != 0 && status == SULFUR_STATUS_SUCCESS) {
        size_t bytes = 0;
        status = sulfur_embed_value_encode_with_limits(&batch, &scope->limits, NULL, 0, &bytes);
        if (status == SULFUR_STATUS_SUCCESS) {
            const sulfur_embed_request request = {.operation = SULFUR_EMBED_CALL,
                .as.call = {.name = "sxi_receive", .arguments = &batch, .count = 1}};
            status = context != NULL ? sulfur_embed_execute(context, &request, NULL) :
                scope->config.submit(&request, scope->config.user);
        }
    }
    scope->retry = context == NULL && status == SULFUR_STATUS_RESOURCE_BUSY;
    for (size_t i = 0; i < scope->config.capacity && count != 0; ++i) {
        sxi_slot *slot = &scope->slots[i];
        sulfur_embed_pair *fields = slot->fields;
        if (fields[0].value.as.u64 == 0) {
            continue;
        }
        if (!scope->retry && slot->token == fields[0].value.as.u64) {
            slot->generation = fields[2].value.as.u64;
            slot->delivered = slot->state != SULFUR_SXI_CHANGED && status == SULFUR_STATUS_SUCCESS;
        }
        fields[0].value.as.u64 = 0;
        sulfur_embed_value_release(&fields[3].value);
    }
    if (scope->retry) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        scope->diagnostics.delivery_status = status;
        scope->diagnostics.dropped += count;
    }
    return status;
}

static sulfur_status sxi_end_tick(sulfur_runtime *runtime, const sulfur_runtime_context *tick, void *user)
{
    (void)runtime;
    (void)tick;
    sulfur_sxi_scope *scope = user;
    sulfur_embed_context *context = scope->config.context;
    if (scope->flushing || scope->closing ||
        (context != NULL && (context->execution_depth != 0 || context->dispatch_depth != 0))) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    scope->commands = 0;
    if (!scope->wake_pending && !scope->retry && !scope->diagnostics.dropped &&
        !scope->diagnostics.denied && !scope->diagnostics.unhandled_rejections) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (context != NULL) {
        ++context->dispatch_depth;
    }
    scope->flushing = true;
    scope->wake_pending = false;
    scope->servicing = true;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0; i < scope->config.capacity; ++i) {
        sxi_slot *slot = &scope->slots[i];
        if (slot->token != 0 && !slot->delivered) {
            status = sxi_service(scope, slot);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
        }
    }
    scope->servicing = false;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sxi_deliver(scope);
    }
    sxi_report(scope);
    scope->flushing = false;
    if (context != NULL) {
        --context->dispatch_depth;
    }
    return status;
}

static sulfur_status sxi_dispose(sulfur_sxi_scope *scope)
{
    scope->closing = true;
    sulfur_status status = sulfur_runtime_hook_remove(scope->runtime, scope->hook);
    for (size_t i = 0; i < scope->config.capacity; ++i) {
        sxi_slot *slot = &scope->slots[i];
        if (slot->token == 0) {
            continue;
        }
        const sulfur_status disarmed = sxi_disarm(scope, slot);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = disarmed;
        }
        if (slot->state == SULFUR_SXI_CHANGED) {
            ++scope->diagnostics.leaked_subscriptions;
        } else if (slot->state == SULFUR_SXI_PENDING || slot->state == SULFUR_SXI_TIMED_OUT ||
                   slot->state == SULFUR_SXI_CANCELLED) {
            scope->diagnostics.abandoned_requests += slot->state == SULFUR_SXI_PENDING;
            if (slot->started) {
                const sulfur_sxi_endpoint *endpoint = &scope->config.endpoints[slot->endpoint];
                endpoint->cancel(slot->token, endpoint->user);
            }
        }
        sxi_clear(scope, slot);
    }
    for (size_t i = 0; i < scope->config.endpoint_count; ++i) {
        sulfur_embed_value_release(&scope->signals[i].value);
    }
    scope->diagnostics.delivery_status = status;
    sxi_report(scope);
    free(scope->slots);
    free(scope->signals);
    free(scope->batch);
    free(scope);
    return status;
}

static void sxi_detach(sulfur_embed_attachment *attachment)
{
    (void)sxi_dispose((sulfur_sxi_scope *)attachment);
}

sulfur_status sulfur_sxi_scope_destroy(sulfur_sxi_scope *scope)
{
    if (scope == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (!sxi_owner(scope)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_embed_context *context = scope->config.context;
    if (scope->flushing || (context != NULL && (context->execution_depth || context->dispatch_depth))) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (context == NULL) {
        return sxi_dispose(scope);
    }
    sulfur_embed_attachment **link = &context->attachments;
    while (*link != &scope->attachment) {
        link = &(*link)->next;
    }
    *link = scope->attachment.next;
    ++context->dispatch_depth;
    const sulfur_status status = sxi_dispose(scope);
    --context->dispatch_depth;
    return status;
}

sulfur_status sulfur_sxi_scope_create(sulfur_runtime *runtime,
    const sulfur_sxi_configuration *config, sulfur_sxi_scope **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (runtime == NULL || config == NULL || config->origin == NULL || *config->origin == '\0' ||
        config->endpoints == NULL || config->endpoint_count == 0 || config->authorize == NULL ||
        config->capacity == 0 || config->capacity > SIZE_MAX / sizeof(sxi_slot) ||
        config->endpoint_count > SIZE_MAX / sizeof(sxi_signal)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_event_loop *loop = NULL;
    sulfur_status status = sulfur_runtime_get_event_loop(runtime, &loop);
    if (status != SULFUR_STATUS_SUCCESS || !sulfur_event_loop_is_owner_thread(loop)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_embed_context *context = config->context;
    const sulfur_execution_policy *policy = config->sandbox_policy;
    sulfur_embed_value_limits limits;
    if (context != NULL) {
        if (!sulfur_embed_context_is_owner(context) || policy != NULL || config->submit != NULL) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (!context->initialized || context->destroying || context->execution_depth || context->dispatch_depth ||
            sxi_context_scope(context) != NULL) {
            return SULFUR_STATUS_RESOURCE_BUSY;
        }
        if ((context->adapter->capabilities & SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_CALL)) == 0) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if (context->sxi_origin != NULL && strcmp(context->sxi_origin, config->origin) != 0) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        policy = context->execution_policy;
        limits = context->value_limits;
    } else {
        if (config->submit == NULL || policy == NULL || policy->mode != SULFUR_EXECUTION_SANDBOXED ||
            sulfur_execution_policy_validate(policy) != SULFUR_STATUS_SUCCESS ||
            sulfur_execution_policy_value_limits(policy, &limits) != SULFUR_STATUS_SUCCESS) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (config->capacity > policy->limits.resources ||
            (policy->limits.events != 0 && config->capacity > policy->limits.events) ||
            (policy->lifetime == SULFUR_EXECUTION_PERSISTENT &&
             config->capacity > policy->session.broker_calls_per_request)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    if (policy != NULL && !sulfur_execution_policy_allows(policy, SULFUR_EXECUTION_BINDING, "sxi", 0)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    for (size_t i = 0; i < config->endpoint_count; ++i) {
        const sulfur_sxi_endpoint *endpoint = &config->endpoints[i];
        if (endpoint->name == NULL || *endpoint->name == '\0' ||
            (endpoint->start == NULL) != (endpoint->cancel == NULL)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        for (size_t j = 0; j < i; ++j) {
            if (strcmp(endpoint->name, config->endpoints[j].name) == 0) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
    }
    sulfur_sxi_scope *scope = calloc(1, sizeof(*scope));
    if (scope == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    scope->config = *config;
    scope->runtime = runtime;
    scope->loop = loop;
    scope->limits = limits;
    scope->payload_limits = limits;
    if (policy != NULL && policy->limits.memory_bytes != 0) {
        const size_t per_slot = policy->limits.memory_bytes / config->capacity;
        if (per_slot < limits.max_decoded_bytes) {
            scope->payload_limits.max_decoded_bytes = per_slot;
        }
        if (per_slot < limits.max_encoded_bytes) {
            scope->payload_limits.max_encoded_bytes = per_slot;
        }
    }
    scope->slots = calloc(config->capacity, sizeof(*scope->slots));
    scope->signals = calloc(config->endpoint_count, sizeof(*scope->signals));
    scope->batch = calloc(config->capacity, sizeof(*scope->batch));
    if (scope->slots == NULL || scope->signals == NULL || scope->batch == NULL) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
        goto fail;
    }
    if (context != NULL) {
        ++context->dispatch_depth;
        if (context->sxi_origin != NULL && context->config.allow_binding != NULL &&
            !context->config.allow_binding("sxi", context->config.policy_user)) {
            --context->dispatch_depth;
            status = SULFUR_STATUS_UNSUPPORTED;
            goto fail;
        }
    }
    for (size_t i = 0; i < config->endpoint_count; ++i) {
        const char *name = config->endpoints[i].name;
        scope->signals[i].allowed =
            (policy == NULL || sulfur_execution_policy_allows(policy, SULFUR_EXECUTION_BINDING, name, 0)) &&
            (context == NULL || context->config.allow_binding == NULL ||
             context->config.allow_binding(name, context->config.policy_user)) &&
            config->authorize(config->origin, name, config->user);
    }
    if (context != NULL) {
        --context->dispatch_depth;
    }
    status = sulfur_runtime_hook_add(runtime, SULFUR_RUNTIME_END_TICK, 0, sxi_end_tick, scope, &scope->hook);
    if (status != SULFUR_STATUS_SUCCESS) {
        goto fail;
    }
    if (context != NULL && context->sxi_origin == NULL) {
        const size_t length = strlen(config->origin) + 1;
        char *origin = malloc(length);
        if (origin == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
            goto fail;
        }
        memcpy(origin, config->origin, length);
        const sulfur_embed_binding binding = {.name = "sxi", .kind = SULFUR_EMBED_BIND_FUNCTION,
            .as.function.call = sxi_commands};
        const sulfur_embed_value_kind argument = SULFUR_EMBED_ARRAY;
        const sulfur_embed_signature signature = {.parameters = &argument, .count = 1, .result = argument};
        status = sulfur_embed_register_typed_binding(context, &binding, &signature);
        if (status != SULFUR_STATUS_SUCCESS) {
            free(origin);
            goto fail;
        }
        context->sxi_origin = origin;
    }
    if (context != NULL) {
        scope->attachment.detach = sxi_detach;
        scope->attachment.next = context->attachments;
        context->attachments = &scope->attachment;
    }
    *out = scope;
    return SULFUR_STATUS_SUCCESS;

fail:
    if (scope->hook != 0) {
        (void)sulfur_runtime_hook_remove(runtime, scope->hook);
    }
    free(scope->slots);
    free(scope->signals);
    free(scope->batch);
    free(scope);
    return status;
}
