#ifndef SULFUR_EMBED_SANDBOX_H
#define SULFUR_EMBED_SANDBOX_H

#include <sulfur/embed/binding.h>
#include <sulfur/sandbox.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_embed_sandbox_broker sulfur_embed_sandbox_broker;

#define SULFUR_EMBED_SANDBOX_HANDLE_BYTES 16U
#define SULFUR_EMBED_SANDBOX_ANY_VALUE SULFUR_EMBED_CALLABLE

typedef struct sulfur_embed_sandbox_handle {
    unsigned char bytes[SULFUR_EMBED_SANDBOX_HANDLE_BYTES];
} sulfur_embed_sandbox_handle;

sulfur_status sulfur_embed_sandbox_encode(const sulfur_embed_value *value, void *data,
    size_t capacity, size_t *size);
sulfur_status sulfur_embed_sandbox_decode(const void *data, size_t size, sulfur_embed_value *value);
sulfur_status sulfur_embed_sandbox_submit(sulfur_sandbox *sandbox, const sulfur_embed_value *request);
sulfur_status sulfur_embed_sandbox_take_reply(sulfur_sandbox *sandbox, sulfur_status *operation,
    sulfur_embed_value *value);
sulfur_status sulfur_embed_sandbox_submit_request(sulfur_sandbox *sandbox, const sulfur_embed_request *request);
#define SULFUR_EMBED_ARTIFACT_POLICY_NAME_BYTES (sizeof("artifact.sha256.") + 64U)
sulfur_status sulfur_embed_sandbox_artifact_policy_name(const void *artifact, size_t size,
    char name[SULFUR_EMBED_ARTIFACT_POLICY_NAME_BYTES]);
sulfur_status sulfur_embed_sandbox_export_wasm_import(sulfur_sandbox *sandbox,
    const sulfur_embed_binding *binding, const char *signature);
sulfur_status sulfur_embed_sandbox_take_execution(sulfur_sandbox *sandbox, sulfur_status *operation,
    sulfur_embed_value *value, sulfur_embed_diagnostic *diagnostic);
sulfur_status sulfur_embed_sandbox_worker_call(sulfur_sandbox_worker *worker, const char *name,
    const sulfur_embed_value *arguments, size_t count, sulfur_embed_value *result);
sulfur_status sulfur_embed_sandbox_broker_create(const sulfur_execution_policy *policy,
    sulfur_embed_sandbox_broker **broker);
sulfur_status sulfur_embed_sandbox_broker_add(sulfur_embed_sandbox_broker *broker,
    const sulfur_embed_binding *binding, const sulfur_embed_value_kind *arguments, size_t count,
    sulfur_embed_value_kind result);
sulfur_status sulfur_embed_sandbox_broker_add_typed(sulfur_embed_sandbox_broker *broker,
    const sulfur_embed_binding *binding, const sulfur_embed_signature *signature);
sulfur_status sulfur_embed_sandbox_broker_remove(sulfur_embed_sandbox_broker *broker, const char *name);
sulfur_status sulfur_embed_sandbox_broker_handle(const void *request, size_t request_size, void *reply,
    size_t reply_capacity, size_t *reply_size, void *broker);
sulfur_status sulfur_embed_sandbox_broker_issue(sulfur_embed_sandbox_broker *broker,
    sulfur_execution_access access, uint64_t identity, sulfur_embed_sandbox_handle *handle);
sulfur_status sulfur_embed_sandbox_broker_resolve(const sulfur_embed_sandbox_broker *broker,
    sulfur_execution_access access, const sulfur_embed_value *handle, uint64_t *identity);
void sulfur_embed_sandbox_broker_revoke(sulfur_embed_sandbox_broker *broker,
    sulfur_execution_access access, uint64_t identity);
void sulfur_embed_sandbox_broker_destroy(sulfur_embed_sandbox_broker *broker);

#ifdef __cplusplus
}
#endif
#endif
