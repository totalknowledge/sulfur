#ifndef SULFUR_EMBED_BINDING_H
#define SULFUR_EMBED_BINDING_H

#include <sulfur/embed.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef sulfur_status (*sulfur_embed_native_function)(sulfur_embed_context *context,
    void *object, const sulfur_embed_value *arguments, size_t count,
    sulfur_embed_value *result, sulfur_embed_diagnostic *diagnostic, void *user);

typedef struct sulfur_embed_native_method {
    const char *name;
    sulfur_embed_native_function call;
    void *user;
} sulfur_embed_native_method;

typedef struct sulfur_embed_native_property {
    const char *name;
    sulfur_embed_native_function get;
    sulfur_embed_native_function set;
    void *user;
} sulfur_embed_native_property;

struct sulfur_embed_native_class {
    sulfur_embed_native_function construct;
    void (*destroy)(void *object, void *user);
    void *user;
    const sulfur_embed_native_method *methods;
    size_t method_count;
    const sulfur_embed_native_property *properties;
    size_t property_count;
};

typedef enum sulfur_embed_binding_kind {
    SULFUR_EMBED_BIND_FUNCTION,
    SULFUR_EMBED_BIND_CONSTANT,
    SULFUR_EMBED_BIND_CLASS,
} sulfur_embed_binding_kind;

struct sulfur_embed_signature {
    const sulfur_embed_value_kind *parameters;
    size_t count;
    sulfur_embed_value_kind result;
    size_t optional_count;
};

typedef struct sulfur_embed_binding_capabilities {
    uint64_t parameters;
    uint64_t results;
    bool optional_arguments;
} sulfur_embed_binding_capabilities;

#define SULFUR_EMBED_TYPE(kind) (UINT64_C(1) << (kind))

sulfur_status sulfur_embed_get_binding_capabilities(const sulfur_embed_context *context,
    sulfur_embed_binding_capabilities *capabilities);

struct sulfur_embed_binding {
    const char *space;
    const char *name;
    sulfur_embed_binding_kind kind;
    union {
        struct { sulfur_embed_native_function call; void *user; } function;
        sulfur_embed_value constant;
        const sulfur_embed_native_class *native_class;
    } as;
};

sulfur_status sulfur_embed_value_native_object(const sulfur_embed_native_class *type,
    void *object, sulfur_embed_value *value);
sulfur_status sulfur_embed_register_bindings(sulfur_embed_context *context,
    const sulfur_embed_binding *bindings, size_t count);
sulfur_status sulfur_embed_register_typed_binding(sulfur_embed_context *context,
    const sulfur_embed_binding *binding, const sulfur_embed_signature *signature);

#ifdef __cplusplus
}
#endif

#endif
