#include <sulfur/embed/binding.h>

#include "embed_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct sulfur_embed_typed_binding {
    sulfur_embed_typed_binding *next;
    sulfur_embed_native_function call;
    void *user;
    size_t count, optional_count;
    sulfur_embed_value_kind result;
    sulfur_embed_value_kind parameters[];
};

static bool supported_type(sulfur_embed_value_kind kind)
{
    return (kind >= SULFUR_EMBED_BOOL && kind <= SULFUR_EMBED_BUFFER) || kind == SULFUR_EMBED_CALLABLE;
}

sulfur_status sulfur_embed_get_binding_capabilities(const sulfur_embed_context *context,
    sulfur_embed_binding_capabilities *capabilities)
{
    if (context == NULL || capabilities == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *capabilities = (sulfur_embed_binding_capabilities){0};
    const uint64_t supported = context->adapter->capabilities;
    if ((supported & (SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_REGISTER_BINDINGS) |
        SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_REGISTER_TYPED_BINDING))) == 0) return SULFUR_STATUS_SUCCESS;
    uint64_t values = 0;
    for (unsigned kind = SULFUR_EMBED_BOOL; kind <= SULFUR_EMBED_BYTES; ++kind) {
        values |= SULFUR_EMBED_TYPE(kind);
    }
    if ((supported & SULFUR_EMBED_TYPED_ARRAYS) != 0) values |= SULFUR_EMBED_TYPE(SULFUR_EMBED_ARRAY);
    if ((supported & SULFUR_EMBED_TYPED_MAPS) != 0) values |= SULFUR_EMBED_TYPE(SULFUR_EMBED_MAP);
    if ((supported & SULFUR_EMBED_TYPED_BUFFERS) != 0) values |= SULFUR_EMBED_TYPE(SULFUR_EMBED_BUFFER);
    if ((supported & SULFUR_EMBED_TYPED_CALLABLES) != 0) values |= SULFUR_EMBED_TYPE(SULFUR_EMBED_CALLABLE);
    capabilities->parameters = values;
    capabilities->results = values | SULFUR_EMBED_TYPE(SULFUR_EMBED_NULL);
    capabilities->optional_arguments = (supported & SULFUR_EMBED_TYPED_OPTIONALS) != 0;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_embed_typed_binding_validate(const sulfur_embed_signature *signature)
{
    if (signature == NULL || signature->optional_count > signature->count ||
        (signature->count != 0 && signature->parameters == NULL) ||
        (signature->result != SULFUR_EMBED_NULL && !supported_type(signature->result))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (signature->count > (SIZE_MAX - sizeof(sulfur_embed_typed_binding)) / sizeof(*signature->parameters) ||
        signature->count > SIZE_MAX / sizeof(sulfur_embed_value)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    for (size_t i = 0; i < signature->count; ++i) {
        if (!supported_type(signature->parameters[i])) return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status marshal_typed_value(const sulfur_embed_value *value, sulfur_embed_value_kind kind,
    sulfur_embed_value *typed)
{
    if (value->kind == kind) {
        if ((kind == SULFUR_EMBED_BYTES && value->as.bytes.size != 0 && value->as.bytes.data == NULL) ||
            (kind == SULFUR_EMBED_STRING && value->as.string.size != 0 && value->as.string.data == NULL) ||
            (kind == SULFUR_EMBED_ARRAY && value->as.array.count != 0 && value->as.array.items == NULL) ||
            (kind == SULFUR_EMBED_MAP && value->as.map.count != 0 && value->as.map.items == NULL)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (kind == SULFUR_EMBED_BUFFER) {
            const sulfur_status status = sulfur_embed_buffer_validate(&value->as.buffer);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        *typed = *value;
        return SULFUR_STATUS_SUCCESS;
    }
    *typed = (sulfur_embed_value){.kind = kind};
    switch (kind) {
    case SULFUR_EMBED_I64:
        return sulfur_embed_value_to_i64(value, &typed->as.i64);
    case SULFUR_EMBED_U64:
        return sulfur_embed_value_to_u64(value, &typed->as.u64);
    case SULFUR_EMBED_F64:
        return sulfur_embed_value_to_f64(value, &typed->as.f64);
    case SULFUR_EMBED_BYTES:
        if (value->kind == SULFUR_EMBED_BUFFER &&
            (value->as.buffer.element == SULFUR_EMBED_U8_ELEMENT || value->as.buffer.element == SULFUR_EMBED_I8_ELEMENT)) {
            const sulfur_status status = sulfur_embed_buffer_contiguous(&value->as.buffer, &typed->as.bytes.size);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            typed->as.bytes.data = typed->as.bytes.size == 0 ? NULL :
                (const unsigned char *)value->as.buffer.data + value->as.buffer.offset;
            typed->owner = value->owner;
            return SULFUR_STATUS_SUCCESS;
        }
        return SULFUR_STATUS_INVALID_ARGUMENT;
    default:
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
}

static sulfur_status call_typed_binding(sulfur_embed_context *context, void *object,
    const sulfur_embed_value *arguments, size_t count, sulfur_embed_value *result,
    sulfur_embed_diagnostic *diagnostic, void *user)
{
    const sulfur_embed_typed_binding *binding = user;
    const size_t required = binding->count - binding->optional_count;
    if (count < required || count > binding->count) {
        snprintf(diagnostic->message, sizeof(diagnostic->message), "Native binding expects %zu through %zu arguments",
            required, binding->count);
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_embed_value *typed = count == 0 ? NULL : malloc(count * sizeof(*typed));
    if (count != 0 && typed == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    for (size_t i = 0; i < count; ++i) {
        if (i >= required && arguments[i].kind == SULFUR_EMBED_NULL) {
            typed[i] = (sulfur_embed_value){0};
            continue;
        }
        const sulfur_status status = marshal_typed_value(&arguments[i], binding->parameters[i], &typed[i]);
        if (status != SULFUR_STATUS_SUCCESS) {
            snprintf(diagnostic->message, sizeof(diagnostic->message), "Native binding argument %zu has the wrong type or range", i + 1);
            free(typed);
            return status;
        }
    }
    sulfur_status status = binding->call(context, object, typed, count, result, diagnostic, binding->user);
    free(typed);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_embed_value converted;
    status = marshal_typed_value(result, binding->result, &converted);
    if (status != SULFUR_STATUS_SUCCESS) {
        snprintf(diagnostic->message, sizeof(diagnostic->message), "Native binding result has the wrong type or range");
        return status;
    }
    if (converted.owner != result->owner) sulfur_embed_value_release(result);
    *result = converted;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_embed_typed_binding_register(sulfur_embed_context *context,
    const sulfur_embed_request *request, sulfur_embed_value *result, sulfur_embed_diagnostic *diagnostic)
{
    const sulfur_embed_signature *signature = request->as.typed_binding.signature;
    sulfur_embed_binding binding = *request->as.typed_binding.binding;
    const size_t size = signature->count * sizeof(*signature->parameters);
    sulfur_embed_typed_binding *registration = malloc(sizeof(*registration) + size);
    if (registration == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    *registration = (sulfur_embed_typed_binding){.call = binding.as.function.call, .user = binding.as.function.user,
        .count = signature->count, .optional_count = signature->optional_count, .result = signature->result};
    if (size != 0) memcpy(registration->parameters, signature->parameters, size);
    binding.as.function.call = call_typed_binding;
    binding.as.function.user = registration;
    registration->next = context->typed_bindings;
    context->typed_bindings = registration;
    const sulfur_embed_request untyped = {.operation = SULFUR_EMBED_REGISTER_BINDINGS, .as.bind = {&binding, 1}};
    return context->adapter->execute(context->state, &untyped, result, diagnostic);
}

void sulfur_embed_typed_bindings_destroy(sulfur_embed_context *context)
{
    while (context->typed_bindings != NULL) {
        sulfur_embed_typed_binding *binding = context->typed_bindings;
        context->typed_bindings = binding->next;
        free(binding);
    }
}

sulfur_status sulfur_embed_register_typed_binding(sulfur_embed_context *context,
    const sulfur_embed_binding *binding, const sulfur_embed_signature *signature)
{
    const sulfur_embed_request request = {.operation = SULFUR_EMBED_REGISTER_TYPED_BINDING,
        .as.typed_binding = {binding, signature}};
    return sulfur_embed_execute(context, &request, NULL);
}

typedef struct native_release {
    const sulfur_embed_native_class *type;
    void *object;
} native_release;

static void destroy_native(void *user)
{
    native_release *ownership = user;
    ownership->type->destroy(ownership->object, ownership->type->user);
    free(ownership);
}

sulfur_status sulfur_embed_value_native_object(const sulfur_embed_native_class *type,
    void *object, sulfur_embed_value *value)
{
    if (type == NULL || type->destroy == NULL || object == NULL ||
        value == NULL || value->owner != NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    native_release *ownership = malloc(sizeof(*ownership));
    if (ownership == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *ownership = (native_release){type, object};
    sulfur_embed_value result = {.kind = SULFUR_EMBED_NATIVE_OBJECT, .as.native_object = {type, object}};
    sulfur_status status = sulfur_embed_value_own(&result, destroy_native, ownership);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(ownership);
        return status;
    }
    *value = result;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_embed_register_bindings(sulfur_embed_context *context,
    const sulfur_embed_binding *bindings, size_t count)
{
    const sulfur_embed_request request = {
        .operation = SULFUR_EMBED_REGISTER_BINDINGS, .as.bind = {bindings, count},
    };
    return sulfur_embed_execute(context, &request, NULL);
}
