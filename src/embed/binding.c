#include <sulfur/embed/binding.h>

#include <stdlib.h>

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
