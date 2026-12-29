#ifndef SULFUR_EMBED_INTERNAL_H
#define SULFUR_EMBED_INTERNAL_H

#include <sulfur/embed.h>

int sulfur_embed_java_runtime_image_fd(void);
extern const char sulfur_embed_java_worker_thread;
sulfur_status embed_sandbox_encode_packet(const sulfur_embed_value *value, const sulfur_embed_value_limits *limits,
    void *data, size_t capacity, size_t *size);
sulfur_status embed_sandbox_decode_packet(const void *data, size_t size, const sulfur_embed_value_limits *limits,
    sulfur_embed_value *value);
/* Describes a failed broker call with the message in its reply, or with the status when the reply holds none. */
void embed_sandbox_call_failed(const char *name, sulfur_status status, const void *reply, size_t size,
    const sulfur_embed_value_limits *limits, sulfur_embed_diagnostic *diagnostic);
typedef sulfur_status (*embed_encode_callable)(const sulfur_embed_value *value, const void **data, size_t *size, void *user);
typedef sulfur_status (*embed_decode_callable)(const void *data, size_t size, sulfur_embed_value *value, void *user);
sulfur_status embed_value_encode(const sulfur_embed_value *value, const sulfur_embed_value_limits *limits,
    void *data, size_t capacity, size_t *size, embed_encode_callable callable, void *user);
sulfur_status embed_value_decode(const void *data, size_t size, const sulfur_embed_value_limits *limits,
    sulfur_embed_value *value, embed_decode_callable callable, void *user);
struct sulfur_sandbox;
struct sulfur_sandbox_worker;
sulfur_status embed_sandbox_worker_call(struct sulfur_sandbox_worker *worker, const char *name,
    const sulfur_embed_value *arguments, size_t count, sulfur_embed_value *result, sulfur_embed_diagnostic *diagnostic);
/* Defined by the sandbox worker transport; see src/sandbox/transport.h. */
void *sandbox_worker_reply(struct sulfur_sandbox_worker *worker, size_t size);
sulfur_status embed_sandbox_submit_packet(struct sulfur_sandbox *sandbox, const sulfur_embed_value *request,
    embed_encode_callable callable, void *user);

#include <threads.h>

typedef struct sulfur_embed_attachment {
    struct sulfur_embed_attachment *next;
    void (*detach)(struct sulfur_embed_attachment *attachment);
} sulfur_embed_attachment;

typedef struct sulfur_embed_typed_binding sulfur_embed_typed_binding;

struct sulfur_embed_context {
    const sulfur_embed_adapter *adapter;
    sulfur_embed_configuration config;
    sulfur_embed_value_limits value_limits;
    sulfur_execution_policy *execution_policy;
    void *state;
    mtx_t ownership;
    thrd_t owner;
    bool owned;
    bool initialized;
    bool destroying;
    unsigned int execution_depth;
    unsigned int dispatch_depth;
    size_t references;
    uint64_t next_attachment;
    sulfur_embed_attachment *attachments;
    sulfur_embed_typed_binding *typed_bindings;
    char *sxi_origin;
    sulfur_embed_diagnostic diagnostic;
};

sulfur_status sulfur_embed_typed_binding_validate(const sulfur_embed_signature *signature);
sulfur_status sulfur_embed_typed_binding_register(sulfur_embed_context *context,
    const sulfur_embed_request *request, sulfur_embed_value *result, sulfur_embed_diagnostic *diagnostic);
void sulfur_embed_typed_bindings_destroy(sulfur_embed_context *context);

#endif
