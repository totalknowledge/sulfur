#include "embed_internal.h"
#include "adapter_internal.h"

#include <sulfur/embed/binding.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct sulfur_embed_registry {
    const sulfur_embed_adapter **adapters;
    size_t count;
};

static bool valid_adapter(const sulfur_embed_adapter *adapter)
{
    return adapter != NULL && adapter->abi_version == SULFUR_EMBED_ABI_VERSION &&
        adapter->struct_size >= offsetof(sulfur_embed_adapter, acquire_thread) && adapter->name != NULL &&
        adapter->name[0] != '\0' && adapter->version != NULL &&
        adapter->create != NULL && adapter->initialize != NULL &&
        adapter->destroy != NULL && adapter->execute != NULL &&
        ((adapter->capabilities & SULFUR_EMBED_INTERRUPTIBLE) == 0U ||
         adapter->interrupt != NULL) &&
        ((adapter->capabilities & SULFUR_EMBED_THREAD_HANDOFF) == 0 ||
         (adapter->struct_size >= offsetof(sulfur_embed_adapter, release_thread) && adapter->acquire_thread != NULL));
}

sulfur_status sulfur_embed_registry_create(sulfur_embed_registry **registry)
{
    if (registry == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *registry = calloc(1U, sizeof(**registry));
    return *registry == NULL ? SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_SUCCESS;
}

void sulfur_embed_registry_destroy(sulfur_embed_registry *registry)
{
    if (registry != NULL) {
        free(registry->adapters);
        free(registry);
    }
}

sulfur_status sulfur_embed_registry_register(sulfur_embed_registry *registry,
                                             const sulfur_embed_adapter *adapter)
{
    if (registry == NULL || !valid_adapter(adapter)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sulfur_embed_registry_find(registry, adapter->name) != NULL) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (registry->count == SIZE_MAX / sizeof(*registry->adapters)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const sulfur_embed_adapter **adapters = realloc(registry->adapters,
        (registry->count + 1U) * sizeof(*adapters));
    if (adapters == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    registry->adapters = adapters;
    registry->adapters[registry->count++] = adapter;
    return SULFUR_STATUS_SUCCESS;
}

const sulfur_embed_adapter *sulfur_embed_registry_find(const sulfur_embed_registry *registry,
                                                        const char *name)
{
    if (registry != NULL && name != NULL) {
        for (size_t i = 0U; i < registry->count; ++i) {
            if (strcmp(registry->adapters[i]->name, name) == 0) {
                return registry->adapters[i];
            }
        }
    }
    return NULL;
}

size_t sulfur_embed_registry_count(const sulfur_embed_registry *registry)
{
    return registry == NULL ? 0U : registry->count;
}

const sulfur_embed_adapter *sulfur_embed_registry_at(const sulfur_embed_registry *registry,
                                                      size_t index)
{
    return index < sulfur_embed_registry_count(registry) ? registry->adapters[index] : NULL;
}

sulfur_status sulfur_embed_context_create(const sulfur_embed_adapter *adapter,
    const sulfur_embed_config *config, sulfur_embed_context **context,
    sulfur_embed_diagnostic *diagnostic)
{
    sulfur_embed_diagnostic local = {0};
    if (diagnostic == NULL) {
        diagnostic = &local;
    }
    *diagnostic = (sulfur_embed_diagnostic){0};
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *context = NULL;
    if (!valid_adapter(adapter)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_embed_config requested = config == NULL ? (sulfur_embed_config){0} : *config;
    const sulfur_execution_policy *policy = requested.execution_policy;
    if (policy != NULL) {
        if (sulfur_execution_policy_validate(policy) != SULFUR_STATUS_SUCCESS) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (policy->mode == SULFUR_EXECUTION_SANDBOXED) {
            diagnostic->kind = SULFUR_EMBED_ERROR_POLICY;
            strcpy(diagnostic->message, "Sandboxed execution requires a separate worker");
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if (policy->lifetime == SULFUR_EXECUTION_PERSISTENT ||
            policy->limits.cpu_time_ns != 0 || policy->limits.output_bytes != 0 ||
            policy->limits.resources != 0 || policy->limits.events != 0) {
            diagnostic->kind = SULFUR_EMBED_ERROR_POLICY;
            strcpy(diagnostic->message, "Requested limits require enforcement outside the in-process adapter");
            return SULFUR_STATUS_UNSUPPORTED;
        }
        if (policy->limits.wall_time_ns != 0 &&
            (requested.time_limit_ns == 0 || policy->limits.wall_time_ns < requested.time_limit_ns)) {
            requested.time_limit_ns = policy->limits.wall_time_ns;
        }
        if (policy->limits.memory_bytes != 0 &&
            (requested.memory_limit_bytes == 0 || policy->limits.memory_bytes < requested.memory_limit_bytes)) {
            requested.memory_limit_bytes = policy->limits.memory_bytes;
        }
    }
    uint64_t required = (requested.time_limit_ns != 0U ? SULFUR_EMBED_TIME_LIMIT : 0U) |
        (requested.memory_limit_bytes != 0U ? SULFUR_EMBED_MEMORY_LIMIT : 0U) |
        (sulfur_embed_module_policy_active(&requested) ? SULFUR_EMBED_MODULE_POLICY : 0U) |
        (requested.require_isolated_context ? SULFUR_EMBED_ISOLATED_CONTEXTS : 0U) |
        (requested.require_concurrent_contexts ? SULFUR_EMBED_CONCURRENT_CONTEXTS : 0U) |
        (policy != NULL && policy->mode == SULFUR_EXECUTION_RESTRICTED ? SULFUR_EMBED_RESTRICTED_EXECUTION : 0U);
    if ((required & ~adapter->capabilities) != 0U) {
        if (policy != NULL) {
            diagnostic->kind = SULFUR_EMBED_ERROR_POLICY;
            strcpy(diagnostic->message, "Adapter lacks a required execution policy capability");
        }
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_embed_context *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->adapter = adapter;
    if (policy != NULL) {
        const sulfur_status status = sulfur_execution_policy_copy(policy, &created->execution_policy);
        if (status != SULFUR_STATUS_SUCCESS) {
            free(created);
            return status;
        }
        requested.execution_policy = created->execution_policy;
    }
    created->config = requested;
    created->owner = thrd_current();
    created->owned = true;
    if (mtx_init(&created->ownership, mtx_plain) != thrd_success) {
        sulfur_execution_policy_destroy(created->execution_policy);
        free(created);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sulfur_status status = adapter->create(created, &created->config, &created->state, diagnostic);
    if (status != SULFUR_STATUS_SUCCESS) {
        if (created->state != NULL) {
            adapter->destroy(created->state);
        }
        sulfur_execution_policy_destroy(created->execution_policy);
        mtx_destroy(&created->ownership);
        free(created);
        return status;
    }
    *context = created;
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_embed_context_is_owner(const sulfur_embed_context *context)
{
    if (context == NULL) return false;
    mtx_t *ownership = &((sulfur_embed_context *)context)->ownership;
    mtx_lock(ownership);
    const bool owner = context->owned && thrd_equal(context->owner, thrd_current());
    mtx_unlock(ownership);
    return owner;
}

sulfur_status sulfur_embed_context_release_thread(sulfur_embed_context *context)
{
    if (!sulfur_embed_context_is_owner(context)) return SULFUR_STATUS_INVALID_ARGUMENT;
    if ((context->adapter->capabilities & SULFUR_EMBED_THREAD_HANDOFF) == 0) return SULFUR_STATUS_UNSUPPORTED;
    if (context->execution_depth != 0 || context->dispatch_depth != 0 || context->destroying ||
        context->attachments != NULL || context->references != 0) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (context->adapter->struct_size >= sizeof(*context->adapter) && context->adapter->release_thread != NULL) {
        ++context->execution_depth;
        const sulfur_status status = context->adapter->release_thread(context->state);
        --context->execution_depth;
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    mtx_lock(&context->ownership);
    context->owned = false;
    mtx_unlock(&context->ownership);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_embed_context_acquire_thread(sulfur_embed_context *context)
{
    if (context == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if ((context->adapter->capabilities & SULFUR_EMBED_THREAD_HANDOFF) == 0) return SULFUR_STATUS_UNSUPPORTED;
    mtx_lock(&context->ownership);
    sulfur_status status = SULFUR_STATUS_RESOURCE_BUSY;
    if (!context->owned) {
        status = context->adapter->acquire_thread(context->state);
        if (status == SULFUR_STATUS_SUCCESS) {
            context->owner = thrd_current();
            context->owned = true;
        }
    }
    mtx_unlock(&context->ownership);
    return status;
}

const sulfur_embed_adapter *sulfur_embed_context_adapter(const sulfur_embed_context *context)
{
    return context == NULL ? NULL : context->adapter;
}

sulfur_status sulfur_embed_context_initialize(sulfur_embed_context *context)
{
    if (!sulfur_embed_context_is_owner(context)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (context->initialized || context->execution_depth != 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    context->diagnostic = (sulfur_embed_diagnostic){0};
    ++context->execution_depth;
    sulfur_status status = context->adapter->initialize(context->state, &context->diagnostic);
    --context->execution_depth;
    context->initialized = status == SULFUR_STATUS_SUCCESS;
    return status;
}

sulfur_status sulfur_embed_context_destroy(sulfur_embed_context *context)
{
    if (context == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (!sulfur_embed_context_is_owner(context)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (context->execution_depth != 0U || context->dispatch_depth != 0U || context->destroying) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    context->destroying = true;
    while (context->attachments != NULL) {
        sulfur_embed_attachment *attachment = context->attachments;
        context->attachments = attachment->next;
        attachment->detach(attachment);
    }
    if (context->references != 0U) {
        context->destroying = false;
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    context->adapter->destroy(context->state);
    sulfur_embed_typed_bindings_destroy(context);
    sulfur_execution_policy_destroy(context->execution_policy);
    mtx_destroy(&context->ownership);
    free(context);
    return SULFUR_STATUS_SUCCESS;
}

static bool name_present(const char *name)
{
    return name != NULL && name[0] != '\0';
}

static sulfur_status check_bindings(const sulfur_embed_request *request,
    const sulfur_embed_config *config, sulfur_embed_diagnostic *diagnostic)
{
    if (request->as.bind.count != 0U && request->as.bind.bindings == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0U; i < request->as.bind.count; ++i) {
        const sulfur_embed_binding *binding = &request->as.bind.bindings[i];
        if (!name_present(binding->name) || (binding->space != NULL && !name_present(binding->space)) ||
            (unsigned int)binding->kind > SULFUR_EMBED_BIND_CLASS ||
            (binding->kind == SULFUR_EMBED_BIND_FUNCTION && binding->as.function.call == NULL)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (binding->kind == SULFUR_EMBED_BIND_CLASS) {
            const sulfur_embed_native_class *type = binding->as.native_class;
            if (type == NULL || type->construct == NULL || type->destroy == NULL ||
                (type->method_count != 0U && type->methods == NULL) ||
                (type->property_count != 0U && type->properties == NULL)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            for (size_t j = 0U; j < type->method_count; ++j) {
                if (!name_present(type->methods[j].name) || type->methods[j].call == NULL) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
            }
            for (size_t j = 0U; j < type->property_count; ++j) {
                const sulfur_embed_native_property *property = &type->properties[j];
                if (!name_present(property->name) || (property->get == NULL && property->set == NULL)) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
            }
        }
        if (config->allow_binding != NULL || config->execution_policy != NULL) {
            const char *name = binding->name;
            char *qualified = NULL;
            if (binding->space != NULL) {
                size_t space_size = strlen(binding->space);
                size_t name_size = strlen(name);
                if (space_size > SIZE_MAX - 2U || name_size > SIZE_MAX - 2U - space_size) {
                    return SULFUR_STATUS_INVALID_RANGE;
                }
                qualified = malloc(space_size + name_size + 2U);
                if (qualified == NULL) {
                    return SULFUR_STATUS_ALLOCATION_FAILED;
                }
                memcpy(qualified, binding->space, space_size);
                qualified[space_size] = '.';
                memcpy(qualified + space_size + 1U, name, name_size + 1U);
                name = qualified;
            }
            bool allowed = (config->execution_policy == NULL || sulfur_execution_policy_allows(
                config->execution_policy, SULFUR_EXECUTION_BINDING, name, 0)) &&
                (config->allow_binding == NULL || config->allow_binding(name, config->policy_user));
            if (!allowed) {
                diagnostic->kind = SULFUR_EMBED_ERROR_POLICY;
                snprintf(diagnostic->message, sizeof(diagnostic->message), "Native binding denied: %s", name);
            }
            free(qualified);
            if (!allowed) {
                return SULFUR_STATUS_UNSUPPORTED;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status check_request(const sulfur_embed_context *context,
    const sulfur_embed_request *request, sulfur_embed_diagnostic *diagnostic)
{
    switch (request->operation) {
    case SULFUR_EMBED_LOAD_SOURCE_FILE:
        if (name_present(request->as.file.path) && context->execution_policy != NULL &&
            (context->execution_policy->mode == SULFUR_EXECUTION_RESTRICTED ||
             !sulfur_execution_policy_allows(context->execution_policy, SULFUR_EXECUTION_FILE_READ,
                request->as.file.path, 0))) {
            diagnostic->kind = SULFUR_EMBED_ERROR_POLICY;
            snprintf(diagnostic->message, sizeof(diagnostic->message), "Source file denied: %s", request->as.file.path);
            return SULFUR_STATUS_UNSUPPORTED;
        }
        return name_present(request->as.file.path) ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
    case SULFUR_EMBED_LOAD_MODULE:
        return name_present(request->as.module.name) &&
            (request->as.module.source != NULL || request->as.module.size == 0U)
            ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
    case SULFUR_EMBED_LOAD_ARTIFACT:
        if (context->execution_policy != NULL && context->execution_policy->mode == SULFUR_EXECUTION_RESTRICTED &&
            (context->adapter->capabilities & SULFUR_EMBED_POLICY_ARTIFACTS) == 0) {
            diagnostic->kind = SULFUR_EMBED_ERROR_POLICY;
            strcpy(diagnostic->message, "Restricted execution requires source");
            return SULFUR_STATUS_UNSUPPORTED;
        }
        return request->as.artifact.data != NULL && request->as.artifact.size != 0U
            ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
    case SULFUR_EMBED_EVALUATE:
        return request->as.evaluate.source != NULL ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
    case SULFUR_EMBED_CALL: {
        const sulfur_embed_value *callable = request->as.call.callable;
        bool named_call = name_present(request->as.call.name) && callable == NULL;
        bool handle_call = request->as.call.name == NULL && callable != NULL &&
            (callable->kind == SULFUR_EMBED_CALLABLE ||
             callable->kind == SULFUR_EMBED_RUNTIME_OBJECT) &&
            callable->as.runtime_object.context == context && callable->as.runtime_object.object != NULL;
        return (named_call || handle_call) && (request->as.call.count == 0U ||
            request->as.call.arguments != NULL) ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    case SULFUR_EMBED_REGISTER_BINDINGS:
        return check_bindings(request, &context->config, diagnostic);
    case SULFUR_EMBED_REGISTER_TYPED_BINDING: {
        const sulfur_embed_binding *binding = request->as.typed_binding.binding;
        const sulfur_embed_signature *signature = request->as.typed_binding.signature;
        if (binding == NULL || binding->kind != SULFUR_EMBED_BIND_FUNCTION) return SULFUR_STATUS_INVALID_ARGUMENT;
        const sulfur_status status = sulfur_embed_typed_binding_validate(signature);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        sulfur_embed_binding_capabilities capabilities;
        (void)sulfur_embed_get_binding_capabilities(context, &capabilities);
        if ((capabilities.results & SULFUR_EMBED_TYPE(signature->result)) == 0 ||
            (signature->optional_count != 0 && !capabilities.optional_arguments)) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        for (size_t i = 0; i < signature->count; ++i) {
            if ((capabilities.parameters & SULFUR_EMBED_TYPE(signature->parameters[i])) == 0) {
                return SULFUR_STATUS_UNSUPPORTED;
            }
        }
        const sulfur_embed_request bindings = {.operation = SULFUR_EMBED_REGISTER_BINDINGS,
            .as.bind = {binding, 1}};
        return check_bindings(&bindings, &context->config, diagnostic);
    }
    case SULFUR_EMBED_READ:
    case SULFUR_EMBED_WRITE:
        return name_present(request->as.variable.name) &&
            (request->operation == SULFUR_EMBED_READ || request->as.variable.value != NULL)
            ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
    default:
        return SULFUR_STATUS_SUCCESS;
    }
}

sulfur_status sulfur_embed_execute(sulfur_embed_context *context,
    const sulfur_embed_request *request, sulfur_embed_value *result)
{
    if (!sulfur_embed_context_is_owner(context) || request == NULL ||
        (result != NULL && result->owner != NULL) ||
        (unsigned int)request->operation >= SULFUR_EMBED_OPERATION_COUNT) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!context->initialized || context->destroying || (context->execution_depth != 0U &&
        (context->adapter->capabilities & SULFUR_EMBED_REENTRANT) == 0U)) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    context->diagnostic = (sulfur_embed_diagnostic){0};
    const uint64_t capabilities = context->adapter->capabilities;
    const bool use_common_marshalling = request->operation == SULFUR_EMBED_REGISTER_TYPED_BINDING &&
        (capabilities & SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_REGISTER_TYPED_BINDING)) == 0 &&
        (capabilities & SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_REGISTER_BINDINGS)) != 0;
    if (!use_common_marshalling && (capabilities & SULFUR_EMBED_SUPPORTS(request->operation)) == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_embed_diagnostic diagnostic = {0};
    sulfur_embed_value returned = {0};
    ++context->execution_depth;
    sulfur_status status = check_request(context, request, &diagnostic);
    if (status == SULFUR_STATUS_SUCCESS && sulfur_embed_module_policy_active(&context->config)) {
        const char *name = request->operation == SULFUR_EMBED_LOAD_MODULE ? request->as.module.name :
            request->operation == SULFUR_EMBED_LOAD_SOURCE_FILE ? request->as.file.path : NULL;
        if (name != NULL && !sulfur_embed_module_allowed(&context->config, name)) {
            diagnostic.kind = SULFUR_EMBED_ERROR_POLICY;
            snprintf(diagnostic.message, sizeof(diagnostic.message), "Module loading denied: %s", name);
            status = SULFUR_STATUS_UNSUPPORTED;
        } else if (request->operation == SULFUR_EMBED_LOAD_ARTIFACT &&
            (context->adapter->capabilities & SULFUR_EMBED_POLICY_ARTIFACTS) == 0) {
            diagnostic.kind = SULFUR_EMBED_ERROR_POLICY;
            strcpy(diagnostic.message, "Module policy requires source with an explicit name");
            status = SULFUR_STATUS_UNSUPPORTED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = use_common_marshalling ? sulfur_embed_typed_binding_register(context, request, &returned, &diagnostic) :
            context->adapter->execute(context->state, request, &returned, &diagnostic);
    }
    if (result != NULL && status == SULFUR_STATUS_SUCCESS) {
        *result = returned;
    } else {
        sulfur_embed_value_release(&returned);
    }
    --context->execution_depth;
    context->diagnostic = diagnostic;
    return status;
}

sulfur_status sulfur_embed_context_open(const char *language, const sulfur_embed_config *config,
    sulfur_embed_context **context, sulfur_embed_diagnostic *diagnostic)
{
    sulfur_embed_diagnostic local = {0};
    if (diagnostic == NULL) {
        diagnostic = &local;
    }
    *diagnostic = (sulfur_embed_diagnostic){0};
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *context = NULL;
    if (!name_present(language)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_embed_adapter *adapter = sulfur_embed_available_adapter(language, diagnostic);
    if (adapter == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_status status = sulfur_embed_context_create(adapter, config, context, diagnostic);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_embed_context_initialize(*context);
        if (status != SULFUR_STATUS_SUCCESS) {
            *diagnostic = *sulfur_embed_last_diagnostic(*context);
            sulfur_embed_context_destroy(*context);
            *context = NULL;
        }
    }
    return status;
}

static sulfur_status execute_loaded_script(sulfur_embed_context **context, const sulfur_embed_request *request,
    sulfur_embed_diagnostic *diagnostic)
{
    sulfur_status status = sulfur_embed_execute(*context, request, NULL);
    if (status != SULFUR_STATUS_SUCCESS) {
        if (diagnostic != NULL) {
            *diagnostic = *sulfur_embed_last_diagnostic(*context);
        }
        sulfur_embed_context_destroy(*context);
        *context = NULL;
    }
    return status;
}

static const char *language_from_location(const char *location)
{
    if (sulfur_embed_source_suffix(location, ".js") || sulfur_embed_source_suffix(location, ".mjs")) {
        return "javascript";
    }
    if (sulfur_embed_source_suffix(location, ".py")) {
        return "python";
    }
    if (sulfur_embed_source_suffix(location, ".wasm")) {
        return "webassembly";
    }
    if (sulfur_embed_source_suffix(location, ".class") || sulfur_embed_source_suffix(location, ".jar")) {
        return "java";
    }
    return NULL;
}

static bool artifact_language(const char *language)
{
    return strcmp(language, "java") == 0 || strcmp(language, "webassembly") == 0;
}

sulfur_status sulfur_embed_load(const char *location, const sulfur_embed_config *config,
    sulfur_embed_context **context, sulfur_embed_diagnostic *diagnostic)
{
    sulfur_embed_diagnostic local = {0};
    if (diagnostic == NULL) {
        diagnostic = &local;
    }
    *diagnostic = (sulfur_embed_diagnostic){0};
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *context = NULL;
    if (!name_present(location)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const char *language = language_from_location(location);
    if (language == NULL) {
        diagnostic->kind = SULFUR_EMBED_ERROR_RUNTIME;
        snprintf(diagnostic->message, sizeof(diagnostic->message), "Could not identify script language: %s", location);
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_status status = sulfur_embed_context_open(language, config, context, diagnostic);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    const sulfur_embed_request file = {.operation = SULFUR_EMBED_LOAD_SOURCE_FILE, .as.file.path = location};
    if (!artifact_language(language)) {
        return execute_loaded_script(context, &file, diagnostic);
    }
    status = check_request(*context, &file, diagnostic);
    char *data = NULL;
    size_t size = 0;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_embed_read_source(location, &data, &size, diagnostic);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_embed_request artifact = {.operation = SULFUR_EMBED_LOAD_ARTIFACT, .as.artifact = {data, size}};
        status = execute_loaded_script(context, &artifact, diagnostic);
        free(data);
    } else {
        sulfur_embed_context_destroy(*context);
        *context = NULL;
    }
    return status;
}

sulfur_status sulfur_embed_load_memory(const char *language, const void *data, size_t size,
    const sulfur_embed_config *config, sulfur_embed_context **context, sulfur_embed_diagnostic *diagnostic)
{
    if (data == NULL) {
        if (context != NULL) {
            *context = NULL;
        }
        if (diagnostic != NULL) {
            *diagnostic = (sulfur_embed_diagnostic){0};
        }
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_embed_context_open(language, config, context, diagnostic);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_embed_request request = artifact_language(language) ?
        (sulfur_embed_request){.operation = SULFUR_EMBED_LOAD_ARTIFACT, .as.artifact = {data, size}} :
        (sulfur_embed_request){.operation = SULFUR_EMBED_EVALUATE, .as.evaluate = {.source = data, .size = size}};
    return execute_loaded_script(context, &request, diagnostic);
}

sulfur_status sulfur_embed_interrupt(sulfur_embed_context *context)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if ((context->adapter->capabilities & SULFUR_EMBED_INTERRUPTIBLE) == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    context->adapter->interrupt(context->state);
    return SULFUR_STATUS_SUCCESS;
}

void *sulfur_embed_native(sulfur_embed_context *context)
{
    return sulfur_embed_context_is_owner(context) && context->initialized &&
        (context->execution_policy == NULL || context->execution_policy->mode == SULFUR_EXECUTION_TRUSTED) &&
        context->adapter->native != NULL ? context->adapter->native(context->state) : NULL;
}

const sulfur_embed_diagnostic *sulfur_embed_last_diagnostic(const sulfur_embed_context *context)
{
    return sulfur_embed_context_is_owner(context) ? &context->diagnostic : NULL;
}

static const unsigned char embed_state_magic[4] = {'S', 'F', 'E', 'S'};

bool sulfur_embed_state_portable(const sulfur_embed_value *value)
{
    if (value == NULL) return false;
    switch (value->kind) {
    case SULFUR_EMBED_NULL:
    case SULFUR_EMBED_BOOL:
    case SULFUR_EMBED_I64:
    case SULFUR_EMBED_U64:
    case SULFUR_EMBED_F64:
    case SULFUR_EMBED_STRING:
    case SULFUR_EMBED_BYTES:
        return true;
    case SULFUR_EMBED_BUFFER:
        return sulfur_embed_buffer_validate(&value->as.buffer) == SULFUR_STATUS_SUCCESS;
    case SULFUR_EMBED_ARRAY:
        for (size_t i = 0U; i < value->as.array.count; ++i) {
            if (!sulfur_embed_state_portable(&value->as.array.items[i])) return false;
        }
        return true;
    case SULFUR_EMBED_MAP:
        for (size_t i = 0U; i < value->as.map.count; ++i) {
            if (!sulfur_embed_state_portable(&value->as.map.items[i].value)) return false;
        }
        return true;
    default:
        return false;
    }
}

static void state_note(sulfur_embed_state_report *report, const char *name, size_t size)
{
    if (report->unsupported++ == 0U) {
        const size_t length = size < sizeof(report->first_unsupported) - 1U ? size : sizeof(report->first_unsupported) - 1U;
        memcpy(report->first_unsupported, name, length);
        report->first_unsupported[length] = '\0';
    }
}

static sulfur_status state_copy(const sulfur_embed_value *value, sulfur_embed_value *copy)
{
    size_t size = 0U;
    sulfur_status status = sulfur_embed_value_encode(value, NULL, 0U, &size);
    unsigned char *bytes = status == SULFUR_STATUS_SUCCESS ? malloc(size != 0U ? size : 1U) : NULL;
    if (status == SULFUR_STATUS_SUCCESS && bytes == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_embed_value_encode(value, bytes, size, &size);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_embed_value_decode(bytes, size, copy);
    free(bytes);
    return status;
}

sulfur_status sulfur_embed_state_capture(sulfur_embed_context *context, const char *const *names, size_t count,
    sulfur_embed_value *state, sulfur_embed_state_report *report)
{
    sulfur_embed_state_report local = {0};
    if (report == NULL) report = &local;
    *report = (sulfur_embed_state_report){0};
    if (context == NULL || state == NULL || state->owner != NULL || (count != 0U && names == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if ((context->adapter->capabilities & SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_READ)) == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_embed_value *values = count != 0U ? calloc(count, sizeof(*values)) : NULL;
    sulfur_embed_pair *pairs = count != 0U ? calloc(count, sizeof(*pairs)) : NULL;
    if (count != 0U && (values == NULL || pairs == NULL)) {
        free(values);
        free(pairs);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    size_t used = 0U;
    for (size_t i = 0U; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        if (names[i] == NULL || names[i][0] == '\0') {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        const sulfur_embed_request request = {.operation = SULFUR_EMBED_READ, .as.variable = {names[i], NULL}};
        const sulfur_status read = sulfur_embed_execute(context, &request, &values[i]);
        if (read != SULFUR_STATUS_SUCCESS || !sulfur_embed_state_portable(&values[i])) {
            state_note(report, names[i], strlen(names[i]));
            continue;
        }
        pairs[used++] = (sulfur_embed_pair){names[i], strlen(names[i]), values[i]};
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_embed_value map = {.kind = SULFUR_EMBED_MAP, .as.map = {pairs, used}};
        status = state_copy(&map, state);
        report->captured = status == SULFUR_STATUS_SUCCESS ? used : 0U;
    }
    for (size_t i = 0U; i < count; ++i) sulfur_embed_value_release(&values[i]);
    free(values);
    free(pairs);
    return status;
}

sulfur_status sulfur_embed_state_restore(sulfur_embed_context *context, const sulfur_embed_value *state,
    sulfur_embed_state_report *report)
{
    sulfur_embed_state_report local = {0};
    if (report == NULL) report = &local;
    *report = (sulfur_embed_state_report){0};
    if (context == NULL || state == NULL || state->kind != SULFUR_EMBED_MAP) return SULFUR_STATUS_INVALID_ARGUMENT;
    if ((context->adapter->capabilities & SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_WRITE)) == 0U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    for (size_t i = 0U; i < state->as.map.count; ++i) {
        const sulfur_embed_pair *pair = &state->as.map.items[i];
        if (pair->key == NULL || pair->key_size == 0U || pair->key_size > 255U ||
            memchr(pair->key, '\0', pair->key_size) != NULL || !sulfur_embed_state_portable(&pair->value)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    for (size_t i = 0U; i < state->as.map.count; ++i) {
        const sulfur_embed_pair *pair = &state->as.map.items[i];
        char name[256];
        memcpy(name, pair->key, pair->key_size);
        name[pair->key_size] = '\0';
        const sulfur_embed_request request = {.operation = SULFUR_EMBED_WRITE, .as.variable = {name, &pair->value}};
        sulfur_embed_value result = {0};
        const sulfur_status status = sulfur_embed_execute(context, &request, &result);
        sulfur_embed_value_release(&result);
        if (status == SULFUR_STATUS_SUCCESS) {
            ++report->restored;
        } else {
            state_note(report, pair->key, pair->key_size);
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_embed_state_encode(const sulfur_embed_value *state, void *data, size_t capacity, size_t *size)
{
    if (state == NULL || size == NULL || state->kind != SULFUR_EMBED_MAP || !sulfur_embed_state_portable(state) ||
        (data == NULL && capacity != 0U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t header = sizeof(embed_state_magic) + sizeof(uint32_t);
    size_t encoded = 0U;
    sulfur_status status = sulfur_embed_value_encode(state, NULL, 0U, &encoded);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    *size = header + encoded;
    if (data == NULL) return SULFUR_STATUS_SUCCESS;
    if (capacity < *size) return SULFUR_STATUS_INVALID_RANGE;
    const uint32_t version = SULFUR_EMBED_STATE_VERSION;
    memcpy(data, embed_state_magic, sizeof(embed_state_magic));
    memcpy((unsigned char *)data + sizeof(embed_state_magic), &version, sizeof(version));
    return sulfur_embed_value_encode(state, (unsigned char *)data + header, capacity - header, &encoded);
}

sulfur_status sulfur_embed_state_decode(const void *data, size_t size, sulfur_embed_value *state)
{
    const size_t header = sizeof(embed_state_magic) + sizeof(uint32_t);
    if (data == NULL || state == NULL || state->owner != NULL || size < header ||
        memcmp(data, embed_state_magic, sizeof(embed_state_magic)) != 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t version;
    memcpy(&version, (const unsigned char *)data + sizeof(embed_state_magic), sizeof(version));
    if (version != SULFUR_EMBED_STATE_VERSION) return SULFUR_STATUS_UNSUPPORTED;
    sulfur_status status = sulfur_embed_value_decode((const unsigned char *)data + header, size - header, state);
    if (status == SULFUR_STATUS_SUCCESS && (state->kind != SULFUR_EMBED_MAP || !sulfur_embed_state_portable(state))) {
        sulfur_embed_value_release(state);
        status = SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return status;
}
