#include <sulfur/embed/sandbox.h>
#include <sulfur/math/hash.h>

#include <stdio.h>
#include <string.h>

static sulfur_embed_value string(const char *value)
{
    return value == NULL ? (sulfur_embed_value){0} :
        (sulfur_embed_value){.kind = SULFUR_EMBED_STRING, .as.string = {value, strlen(value)}};
}

sulfur_status sulfur_embed_sandbox_artifact_policy_name(const void *artifact, size_t size,
    char name[SULFUR_EMBED_ARTIFACT_POLICY_NAME_BYTES])
{
    if (artifact == NULL || size == 0 || name == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (size > SULFUR_SANDBOX_REQUEST_BYTES) return SULFUR_STATUS_INVALID_RANGE;
    sulfur_sha256_digest digest;
    const sulfur_status status = sulfur_sha256_single(artifact, size, &digest);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    static const char prefix[] = "artifact.sha256.";
    static const char hex[] = "0123456789abcdef";
    memcpy(name, prefix, sizeof(prefix) - 1);
    size_t offset = sizeof(prefix) - 1;
    for (size_t i = 0; i < sizeof(digest.bytes); ++i) {
        name[offset++] = hex[digest.bytes[i] >> 4];
        name[offset++] = hex[digest.bytes[i] & 15];
    }
    name[offset] = '\0';
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status export_binding(sulfur_sandbox *sandbox, const sulfur_embed_request *request,
    sulfur_embed_value *fields)
{
    if (request->as.bind.count != 1 || request->as.bind.bindings == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_embed_binding *binding = request->as.bind.bindings;
    if (binding->kind != SULFUR_EMBED_BIND_FUNCTION || binding->name == NULL || *binding->name == '\0') {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const char *space = binding->space == NULL ? "" : binding->space;
    char qualified[256];
    const int length = snprintf(qualified, sizeof(qualified), "%s%s%s", space, *space == '\0' ? "" : ".", binding->name);
    if (length < 0 || (size_t)length >= sizeof(qualified)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (!sulfur_sandbox_allows(sandbox, SULFUR_EXECUTION_BINDING, qualified, 0)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    fields[1] = string(space);
    fields[2] = string(binding->name);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_embed_sandbox_submit_request(sulfur_sandbox *sandbox, const sulfur_embed_request *request)
{
    if (sandbox == NULL || request == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_embed_value fields[4] = {{.kind = SULFUR_EMBED_U64, .as.u64 = request->operation}};
    sulfur_embed_value types[33], binding_space[2];
    switch (request->operation) {
    case SULFUR_EMBED_EVALUATE:
        if (request->as.evaluate.source == NULL) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        fields[1] = string(request->as.evaluate.filename);
        fields[2] = (sulfur_embed_value){.kind = SULFUR_EMBED_STRING,
            .as.string = {request->as.evaluate.source, request->as.evaluate.size}};
        fields[3] = (sulfur_embed_value){.kind = SULFUR_EMBED_BOOL, .as.boolean = request->as.evaluate.expression};
        break;
    case SULFUR_EMBED_LOAD_MODULE:
        if (!sulfur_sandbox_allows(sandbox, SULFUR_EXECUTION_MODULE, request->as.module.name, 0) ||
            request->as.module.source == NULL) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        fields[1] = string(request->as.module.name);
        fields[2] = (sulfur_embed_value){.kind = SULFUR_EMBED_STRING,
            .as.string = {request->as.module.source, request->as.module.size}};
        break;
    case SULFUR_EMBED_LOAD_ARTIFACT: {
        char name[SULFUR_EMBED_ARTIFACT_POLICY_NAME_BYTES];
        const sulfur_status status = sulfur_embed_sandbox_artifact_policy_name(
            request->as.artifact.data, request->as.artifact.size, name);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        fields[1] = (sulfur_embed_value){.kind = SULFUR_EMBED_BOOL,
            .as.boolean = sulfur_sandbox_allows(sandbox, SULFUR_EXECUTION_MODULE, name, 0)};
        fields[2] = (sulfur_embed_value){.kind = SULFUR_EMBED_BYTES,
            .as.bytes = {request->as.artifact.data, request->as.artifact.size}};
        break;
    }
    case SULFUR_EMBED_CALL:
        if (request->as.call.name == NULL || *request->as.call.name == '\0' || request->as.call.callable != NULL) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        fields[1] = string(request->as.call.name);
        fields[2] = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY,
            .as.array = {request->as.call.arguments, request->as.call.count}};
        break;
    case SULFUR_EMBED_REGISTER_BINDINGS: {
        const sulfur_status status = export_binding(sandbox, request, fields);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        break;
    }
    case SULFUR_EMBED_REGISTER_TYPED_BINDING: {
        const sulfur_embed_binding *binding = request->as.typed_binding.binding;
        const sulfur_embed_signature *signature = request->as.typed_binding.signature;
        if (binding == NULL || signature == NULL || signature->count > 32 || signature->optional_count > signature->count ||
            (signature->count != 0 && signature->parameters == NULL)) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (binding->space != NULL && !sulfur_sandbox_allows(sandbox, SULFUR_EXECUTION_MODULE,
            binding->space, 0)) return SULFUR_STATUS_UNSUPPORTED;
        const sulfur_embed_request legacy = {.operation = SULFUR_EMBED_REGISTER_BINDINGS, .as.bind = {binding, 1}};
        const sulfur_status status = export_binding(sandbox, &legacy, fields);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        for (size_t i = 0; i <= signature->count; ++i) {
            const sulfur_embed_value_kind kind = i == 0 ? signature->result : signature->parameters[i - 1];
            if ((unsigned)kind > SULFUR_EMBED_BUFFER || (i != 0 && kind == SULFUR_EMBED_NULL))
                return SULFUR_STATUS_UNSUPPORTED;
            types[i] = (sulfur_embed_value){.kind = SULFUR_EMBED_U64, .as.u64 = kind};
        }
        if (signature->optional_count != 0) {
            binding_space[0] = fields[1];
            binding_space[1] = (sulfur_embed_value){.kind = SULFUR_EMBED_U64, .as.u64 = signature->optional_count};
            fields[1] = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY, .as.array = {binding_space, 2}};
        }
        fields[3] = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY, .as.array = {types, signature->count + 1}};
        break;
    }
    case SULFUR_EMBED_READ:
    case SULFUR_EMBED_WRITE:
        if (request->as.variable.name == NULL || *request->as.variable.name == '\0' ||
            (request->operation == SULFUR_EMBED_WRITE && request->as.variable.value == NULL)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        fields[1] = string(request->as.variable.name);
        if (request->operation == SULFUR_EMBED_WRITE) {
            fields[2] = *request->as.variable.value;
        }
        break;
    case SULFUR_EMBED_PROCESS_TASKS:
        fields[2] = (sulfur_embed_value){.kind = SULFUR_EMBED_U64, .as.u64 = request->as.tasks.limit};
        break;
    case SULFUR_EMBED_COLLECT:
        break;
    default:
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const sulfur_embed_value encoded = {.kind = SULFUR_EMBED_ARRAY, .as.array = {fields, 4}};
    return sulfur_embed_sandbox_submit(sandbox, &encoded);
}

sulfur_status sulfur_embed_sandbox_export_wasm_import(sulfur_sandbox *sandbox,
    const sulfur_embed_binding *binding, const char *signature)
{
    if (sandbox == NULL || binding == NULL || binding->space == NULL || signature == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!sulfur_sandbox_allows(sandbox, SULFUR_EXECUTION_MODULE, binding->space, 0)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const sulfur_embed_request request = {.operation = SULFUR_EMBED_REGISTER_BINDINGS,
        .as.bind = {.bindings = binding, .count = 1}};
    sulfur_embed_value fields[4] = {
        {.kind = SULFUR_EMBED_U64, .as.u64 = request.operation},
        {0}, {0}, string(signature),
    };
    const sulfur_status status = export_binding(sandbox, &request, fields);
    const sulfur_embed_value encoded = {.kind = SULFUR_EMBED_ARRAY, .as.array = {fields, 4}};
    return status == SULFUR_STATUS_SUCCESS ? sulfur_embed_sandbox_submit(sandbox, &encoded) : status;
}

sulfur_status sulfur_embed_sandbox_take_execution(sulfur_sandbox *sandbox, sulfur_status *operation,
    sulfur_embed_value *value, sulfur_embed_diagnostic *diagnostic)
{
    if (operation == NULL || (value != NULL && value->owner != NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (diagnostic != NULL) {
        *diagnostic = (sulfur_embed_diagnostic){0};
    }
    sulfur_embed_value packet = {0};
    sulfur_status status = sulfur_embed_sandbox_take_reply(sandbox, operation, &packet);
    if (status == SULFUR_STATUS_SUCCESS && packet.kind != SULFUR_EMBED_NULL) {
        if (packet.kind != SULFUR_EMBED_ARRAY || packet.as.array.count != 5) {
            status = SULFUR_STATUS_INVALID_PROGRAM;
        } else {
            const sulfur_embed_value *fields = packet.as.array.items;
            if (fields[1].kind != SULFUR_EMBED_U64 || fields[1].as.u64 > SULFUR_EMBED_ERROR_POLICY ||
                fields[2].kind != SULFUR_EMBED_I64 || fields[3].kind != SULFUR_EMBED_STRING ||
                fields[4].kind != SULFUR_EMBED_STRING ||
                fields[3].as.string.size >= sizeof(((sulfur_embed_diagnostic *)0)->message) ||
                fields[4].as.string.size >= sizeof(((sulfur_embed_diagnostic *)0)->detail)) {
                status = SULFUR_STATUS_INVALID_PROGRAM;
            } else {
                if (diagnostic != NULL) {
                    diagnostic->kind = fields[1].as.u64;
                    diagnostic->native_code = fields[2].as.i64;
                    memcpy(diagnostic->message, fields[3].as.string.data, fields[3].as.string.size);
                    memcpy(diagnostic->detail, fields[4].as.string.data, fields[4].as.string.size);
                }
                if (*operation == SULFUR_STATUS_SUCCESS && value != NULL) {
                    status = sulfur_embed_value_retain(&fields[0], value);
                }
            }
        }
    }
    sulfur_embed_value_release(&packet);
    return status;
}
