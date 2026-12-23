#include "embed_internal.h"

#include <sulfur/embed/runtime.h>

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
