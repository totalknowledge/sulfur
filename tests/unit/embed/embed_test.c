#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/embed/binding.h>

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <threads.h>

typedef struct fixture {
    size_t initialized;
    size_t destroyed;
    atomic_bool interrupted;
    bool fail_create;
} fixture;

static sulfur_status create(sulfur_embed_context *context, const sulfur_embed_config *config,
                             void **state, sulfur_embed_diagnostic *diagnostic)
{
    (void)context;
    (void)diagnostic;
    fixture *test = config->policy_user;
    *state = test;
    return test->fail_create ? SULFUR_STATUS_INITIALIZATION_FAILED : SULFUR_STATUS_SUCCESS;
}

static sulfur_status initialize(void *state, sulfur_embed_diagnostic *diagnostic)
{
    (void)diagnostic;
    ++((fixture *)state)->initialized;
    return SULFUR_STATUS_SUCCESS;
}

static void destroy(void *state)
{
    ++((fixture *)state)->destroyed;
}

static sulfur_status execute(void *state, const sulfur_embed_request *request,
    sulfur_embed_value *result, sulfur_embed_diagnostic *diagnostic)
{
    (void)state;
    (void)request;
    (void)result;
    diagnostic->kind = SULFUR_EMBED_ERROR_RUNTIME;
    snprintf(diagnostic->message, sizeof(diagnostic->message), "test failure");
    return SULFUR_STATUS_INVALID_PROGRAM;
}

static void interrupt(void *state)
{
    atomic_store(&((fixture *)state)->interrupted, true);
}

static const sulfur_embed_adapter adapter = {
    .abi_version = SULFUR_EMBED_ABI_VERSION, .struct_size = sizeof(adapter),
    .name = "test", .version = "1",
    .capabilities = SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_EVALUATE) |
        SULFUR_EMBED_SUPPORTS(SULFUR_EMBED_REGISTER_BINDINGS) | SULFUR_EMBED_INTERRUPTIBLE |
        SULFUR_EMBED_RESTRICTED_EXECUTION,
    .create = create, .initialize = initialize, .destroy = destroy,
    .execute = execute, .interrupt = interrupt,
};

static int interrupt_on_worker(void *user)
{
    sulfur_embed_context *context = user;
    const sulfur_embed_request request = {.operation = SULFUR_EMBED_EVALUATE};
    if (sulfur_embed_execute(context, &request, NULL) != SULFUR_STATUS_INVALID_ARGUMENT) {
        return 1;
    }
    return sulfur_embed_interrupt(context) == SULFUR_STATUS_SUCCESS ? 0 : 1;
}

static void test_lifecycle(void **unused)
{
    (void)unused;
    sulfur_embed_registry *registry = NULL;
    assert_int_equal(sulfur_embed_registry_create(&registry), SULFUR_STATUS_SUCCESS);
    sulfur_embed_adapter bad = adapter;
    ++bad.abi_version;
    assert_int_equal(sulfur_embed_registry_register(registry, &bad), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_embed_registry_register(registry, &adapter), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_registry_register(registry, &adapter), SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(sulfur_embed_registry_count(registry), 1U);
    assert_ptr_equal(sulfur_embed_registry_find(registry, "test"), &adapter);
    assert_ptr_equal(sulfur_embed_registry_at(registry, 0U), &adapter);
    assert_null(sulfur_embed_registry_at(registry, 1U));
    fixture test = {0};
    sulfur_embed_config config = {.policy_user = &test, .memory_limit_bytes = 256U};
    sulfur_embed_context *context = NULL;
    assert_int_equal(sulfur_embed_context_create(&adapter, &config, &context, NULL),
                     SULFUR_STATUS_UNSUPPORTED);
    config.memory_limit_bytes = 0U;
    config.require_concurrent_contexts = true;
    assert_int_equal(sulfur_embed_context_create(&adapter, &config, &context, NULL),
                     SULFUR_STATUS_UNSUPPORTED);
    config.require_concurrent_contexts = false;
    test.fail_create = true;
    assert_int_equal(sulfur_embed_context_create(&adapter, &config, &context, NULL),
                     SULFUR_STATUS_INITIALIZATION_FAILED);
    assert_null(context);
    assert_int_equal(test.destroyed, 1U);
    test.fail_create = false;
    assert_int_equal(sulfur_embed_context_create(&adapter, &config, &context, NULL), SULFUR_STATUS_SUCCESS);
    sulfur_embed_registry_destroy(registry);
    sulfur_embed_request request = {.operation = SULFUR_EMBED_EVALUATE, .as.evaluate.source = ""};
    assert_int_equal(sulfur_embed_execute(context, &request, NULL), SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(sulfur_embed_context_initialize(context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test.initialized, 1U);
    assert_int_equal(sulfur_embed_context_initialize(context), SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(sulfur_embed_execute(context, &request, NULL), SULFUR_STATUS_INVALID_PROGRAM);
    assert_string_equal(sulfur_embed_last_diagnostic(context)->message, "test failure");
    request.operation = SULFUR_EMBED_COLLECT;
    assert_int_equal(sulfur_embed_execute(context, &request, NULL), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_embed_last_diagnostic(context)->kind, SULFUR_EMBED_ERROR_NONE);
    thrd_t worker;
    assert_int_equal(thrd_create(&worker, interrupt_on_worker, context), thrd_success);
    int worker_result = 1;
    assert_int_equal(thrd_join(worker, &worker_result), thrd_success);
    assert_int_equal(worker_result, 0);
    assert_true(atomic_load(&test.interrupted));
    assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test.destroyed, 2U);
}

static void test_values(void **unused)
{
    (void)unused;
    char bytes[] = "abc";
    const sulfur_embed_pair entries[] = {{
        .key = "data", .key_size = 4U,
        .value = {.kind = SULFUR_EMBED_BYTES, .as.bytes = {bytes, 3U}},
    }};
    const sulfur_embed_value borrowed = {.kind = SULFUR_EMBED_MAP, .as.map = {entries, 1U}};
    sulfur_embed_value value = {0};
    sulfur_embed_value second = {0};
    assert_int_equal(sulfur_embed_value_retain(&borrowed, &value), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_value_retain(&value, &second), SULFUR_STATUS_SUCCESS);
    sulfur_embed_value_release(&value);
    bytes[0] = 'z';
    assert_string_equal(second.as.map.items[0].key, "data");
    assert_memory_equal(second.as.map.items[0].value.as.bytes.data, "abc", 3U);
    sulfur_embed_value_release(&second);
    sulfur_embed_value_release(&second);

    sulfur_embed_value number = {.kind = SULFUR_EMBED_U64, .as.u64 = UINT64_MAX};
    double real = 0;
    assert_int_equal(sulfur_embed_value_to_f64(&number, &real), SULFUR_STATUS_INVALID_RANGE);
    number.as.u64 = UINT64_C(1) << 63U;
    assert_int_equal(sulfur_embed_value_to_f64(&number, &real), SULFUR_STATUS_SUCCESS);
    int64_t integer = 0;
    assert_int_equal(sulfur_embed_value_to_i64(&number, &integer), SULFUR_STATUS_INVALID_RANGE);
}

static void test_buffers(void **unused)
{
    (void)unused;
    double data[6] = {0};
    const size_t shape[] = {2U, 3U};
    const ptrdiff_t strides[] = {24, -8};
    sulfur_embed_buffer buffer = {
        .data = data, .size = sizeof(data), .element = SULFUR_EMBED_F64_ELEMENT,
        .alignment = alignof(double), .dimensions = 2U, .shape = shape, .writable = true,
    };
    size_t bytes = 0U;
    assert_int_equal(sulfur_embed_buffer_contiguous(&buffer, &bytes), SULFUR_STATUS_SUCCESS);
    assert_int_equal(bytes, sizeof(data));
    buffer.strides = strides;
    assert_int_equal(sulfur_embed_buffer_validate(&buffer), SULFUR_STATUS_INVALID_RANGE);
    buffer.offset = 16U;
    assert_int_equal(sulfur_embed_buffer_validate(&buffer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_buffer_contiguous(&buffer, &bytes), SULFUR_STATUS_UNSUPPORTED);
    buffer.offset = 17U;
    assert_int_equal(sulfur_embed_buffer_validate(&buffer), SULFUR_STATUS_INVALID_RANGE);
}

static bool allow_binding(const char *name, void *user)
{
    (void)user;
    return strcmp(name, "scientific.allowed") == 0;
}

static void test_bindings(void **unused)
{
    (void)unused;
    fixture test = {0};
    sulfur_embed_config config = {.allow_binding = allow_binding, .policy_user = &test};
    sulfur_embed_context *context = NULL;
    assert_int_equal(sulfur_embed_context_create(&adapter, &config, &context, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_context_initialize(context), SULFUR_STATUS_SUCCESS);
    sulfur_embed_binding binding = {
        .space = "scientific", .name = "denied", .kind = SULFUR_EMBED_BIND_CONSTANT,
        .as.constant = {.kind = SULFUR_EMBED_I64, .as.i64 = 42},
    };
    assert_int_equal(sulfur_embed_register_bindings(context, &binding, 1U), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_embed_last_diagnostic(context)->kind, SULFUR_EMBED_ERROR_POLICY);
    binding.name = "allowed";
    assert_int_equal(sulfur_embed_register_bindings(context, &binding, 1U), SULFUR_STATUS_INVALID_PROGRAM);
    assert_int_equal(sulfur_embed_last_diagnostic(context)->kind, SULFUR_EMBED_ERROR_RUNTIME);
    assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
}

static void test_execution_policy(void **unused)
{
    (void)unused;
    sulfur_execution_policy policy;
    assert_int_equal(sulfur_execution_policy_default(SULFUR_EXECUTION_X3D, &policy), SULFUR_STATUS_SUCCESS);
    assert_int_equal(policy.mode, SULFUR_EXECUTION_SANDBOXED);
    assert_true(policy.limits.memory_bytes > 0);
    assert_false(sulfur_execution_policy_allows(&policy, SULFUR_EXECUTION_MODULE, "example", 0));
    fixture test = {0};
    sulfur_embed_config config = {.execution_policy = &policy, .policy_user = &test, .allow_binding = allow_binding};
    sulfur_embed_context *context = NULL;
    sulfur_embed_diagnostic diagnostic = {0};
    assert_int_equal(sulfur_embed_context_create(&adapter, &config, &context, &diagnostic), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(diagnostic.kind, SULFUR_EMBED_ERROR_POLICY);
    assert_null(context);
    assert_int_equal(test.initialized, 0U);
    assert_int_equal(test.destroyed, 0U);

    char name[] = "scientific.allowed";
    sulfur_execution_grant grants[] = {
        {.access = SULFUR_EXECUTION_FILE_READ, .name = "/assets", .descendants = true},
        {.access = SULFUR_EXECUTION_SCENE, .identity = 3},
        {.access = SULFUR_EXECUTION_BINDING, .name = name},
        {.access = SULFUR_EXECUTION_BINDING, .name = "scientific.denied"},
    };
    policy = (sulfur_execution_policy){.mode = SULFUR_EXECUTION_RESTRICTED,
        .grants = grants, .grant_count = sizeof(grants) / sizeof(grants[0]), .unrestricted_module_imports = true};
    assert_true(sulfur_execution_policy_allows(&policy, SULFUR_EXECUTION_FILE_READ, "/assets/scene", 0));
    assert_false(sulfur_execution_policy_allows(&policy, SULFUR_EXECUTION_FILE_READ, "/assets/../scene", 0));
    assert_false(sulfur_execution_policy_allows(&policy, SULFUR_EXECUTION_FILE_READ, "/assets-extra/scene", 0));
    assert_false(sulfur_execution_policy_allows(&policy, SULFUR_EXECUTION_FILE_WRITE, "/assets/scene", 0));
    assert_true(sulfur_execution_policy_allows(&policy, SULFUR_EXECUTION_SCENE, NULL, 3));
    assert_false(sulfur_execution_policy_allows(&policy, SULFUR_EXECUTION_RESOURCE, NULL, 3));
    grants[0].name = "/assets/../outside";
    assert_int_equal(sulfur_execution_policy_validate(&policy), SULFUR_STATUS_INVALID_ARGUMENT);
    grants[0].name = "/assets";
    const sulfur_execution_grant namespaces[] = {
        {.access = SULFUR_EXECUTION_BINDING, .name = "engine.math", .descendants = true},
        {.access = SULFUR_EXECUTION_MODULE, .name = "engine", .descendants = true},
    };
    const sulfur_execution_policy scoped = {.mode = SULFUR_EXECUTION_RESTRICTED,
        .grants = namespaces, .grant_count = 2};
    assert_int_equal(sulfur_execution_policy_validate(&scoped), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_execution_policy_allows(&scoped, SULFUR_EXECUTION_BINDING, "engine.math.add", 0));
    assert_false(sulfur_execution_policy_allows(&scoped, SULFUR_EXECUTION_BINDING, "engine.mathematics.add", 0));
    assert_false(sulfur_execution_policy_allows(&scoped, SULFUR_EXECUTION_BINDING, "engine.math..add", 0));
    assert_true(sulfur_execution_policy_allows(&scoped, SULFUR_EXECUTION_MODULE, "engine.tools.future", 0));
    assert_true(sulfur_execution_policy_allows(&scoped, SULFUR_EXECUTION_MODULE, "engine/tools/main.js", 0));
    assert_false(sulfur_execution_policy_allows(&scoped, SULFUR_EXECUTION_MODULE, "engine/tools/../outside", 0));
    assert_false(sulfur_execution_policy_allows(&scoped, SULFUR_EXECUTION_MODULE, "engines/tools", 0));
    assert_int_equal(sulfur_embed_context_create(&adapter, &config, &context, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_context_initialize(context), SULFUR_STATUS_SUCCESS);
    name[0] = 'x';
    sulfur_embed_binding binding = {
        .space = "scientific", .name = "allowed", .kind = SULFUR_EMBED_BIND_CONSTANT,
        .as.constant = {.kind = SULFUR_EMBED_I64, .as.i64 = 42},
    };
    assert_int_equal(sulfur_embed_register_bindings(context, &binding, 1U), SULFUR_STATUS_INVALID_PROGRAM);
    binding.name = "denied";
    assert_int_equal(sulfur_embed_register_bindings(context, &binding, 1U), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_lifecycle), cmocka_unit_test(test_values), cmocka_unit_test(test_buffers),
        cmocka_unit_test(test_bindings), cmocka_unit_test(test_execution_policy),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
