#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/embed/binding.h>

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>

#ifdef __linux__
static size_t allocations_until_failure = SIZE_MAX;

void *__real_malloc(size_t size);
void *__real_calloc(size_t count, size_t size);
void *__real_realloc(void *data, size_t size);

static bool fail_allocation(void)
{
    return allocations_until_failure != SIZE_MAX && allocations_until_failure-- == 0;
}

void *__wrap_malloc(size_t size)
{
    return fail_allocation() ? NULL : __real_malloc(size);
}

void *__wrap_calloc(size_t count, size_t size)
{
    return fail_allocation() ? NULL : __real_calloc(count, size);
}

void *__wrap_realloc(void *data, size_t size)
{
    return fail_allocation() ? NULL : __real_realloc(data, size);
}
#endif

typedef struct fixture {
    size_t initialized;
    size_t destroyed;
    atomic_bool interrupted;
    bool fail_create;
    const sulfur_embed_value_limits *value_limits;
} fixture;

static sulfur_status create(sulfur_embed_context *context, const sulfur_embed_configuration *config,
                             void **state, sulfur_embed_diagnostic *diagnostic)
{
    (void)context;
    (void)diagnostic;
    fixture *test = config->policy_user;
    test->value_limits = config->value_limits;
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
    sulfur_embed_configuration config = {.policy_user = &test, .memory_limit_bytes = 256U};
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

static sulfur_status encode_copy(const sulfur_embed_value *value, const sulfur_embed_value_limits *limits,
    unsigned char **bytes, size_t *size)
{
    *bytes = NULL;
    sulfur_status status = sulfur_embed_value_encode_with_limits(value, limits, NULL, 0U, size);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    *bytes = malloc(*size);
    assert_non_null(*bytes);
    return sulfur_embed_value_encode_with_limits(value, limits, *bytes, *size, size);
}

static sulfur_embed_value_limits defaults(void)
{
    sulfur_embed_value_limits limits = {0};
    assert_int_equal(sulfur_embed_value_limits_default(&limits), SULFUR_STATUS_SUCCESS);
    return limits;
}

static sulfur_embed_value *nested_arrays(size_t depth)
{
    sulfur_embed_value *chain = calloc(depth, sizeof(*chain));
    assert_non_null(chain);
    for (size_t i = 0U; i + 1U < depth; ++i) {
        chain[i] = (sulfur_embed_value){.kind = SULFUR_EMBED_ARRAY, .as.array = {&chain[i + 1U], 1U}};
    }
    chain[depth - 1U] = (sulfur_embed_value){.kind = SULFUR_EMBED_I64, .as.i64 = (int64_t)depth};
    return chain;
}

static size_t decoded_depth(const sulfur_embed_value *value)
{
    size_t depth = 1U;
    while (value->kind == SULFUR_EMBED_ARRAY && value->as.array.count == 1U) {
        value = &value->as.array.items[0];
        ++depth;
    }
    return value->kind == SULFUR_EMBED_I64 && value->as.i64 >= (int64_t)depth ? depth : 0U;
}

static void test_value_limits_defaults(void **unused)
{
    (void)unused;
    const sulfur_embed_value_limits limits = defaults();
    assert_int_equal(limits.max_nodes, 1048576U);
    assert_int_equal(limits.max_depth, 64U);
    assert_int_equal(limits.max_encoded_bytes, 16U * 1024U * 1024U);
    assert_int_equal(limits.max_decoded_bytes, 128U * 1024U * 1024U);
    assert_int_equal(sulfur_embed_value_limits_default(NULL), SULFUR_STATUS_INVALID_ARGUMENT);

    double samples[3] = {1.0, 2.0, 3.0};
    const size_t shape[] = {3U};
    const sulfur_embed_value items[] = {
        {.kind = SULFUR_EMBED_STRING, .as.string = {"text", 4U}},
        {.kind = SULFUR_EMBED_BUFFER, .as.buffer = {.data = samples, .size = sizeof(samples),
            .element = SULFUR_EMBED_F64_ELEMENT, .dimensions = 1U, .shape = shape}},
    };
    const sulfur_embed_pair entries[] = {{"list", 4U, {.kind = SULFUR_EMBED_ARRAY, .as.array = {items, 2U}}},
        {"flag", 4U, {.kind = SULFUR_EMBED_BOOL, .as.boolean = true}}};
    const sulfur_embed_value map = {.kind = SULFUR_EMBED_MAP, .as.map = {entries, 2U}};
    size_t size = 0U, limited = 0U;
    assert_int_equal(sulfur_embed_value_encode(&map, NULL, 0U, &size), SULFUR_STATUS_SUCCESS);
    unsigned char *plain = malloc(size), *bytes = NULL;
    assert_non_null(plain);
    assert_int_equal(sulfur_embed_value_encode(&map, plain, size, &size), SULFUR_STATUS_SUCCESS);
    assert_int_equal(encode_copy(&map, &limits, &bytes, &limited), SULFUR_STATUS_SUCCESS);
    assert_int_equal(limited, size);
    assert_memory_equal(plain, bytes, size);
    sulfur_embed_value decoded = {0};
    assert_int_equal(sulfur_embed_value_decode(plain, size, &decoded), SULFUR_STATUS_SUCCESS);
    assert_int_equal(decoded.kind, SULFUR_EMBED_MAP);
    assert_string_equal(decoded.as.map.items[0].key, "list");
    const sulfur_embed_value *list = &decoded.as.map.items[0].value;
    assert_string_equal(list->as.array.items[0].as.string.data, "text");
    assert_memory_equal(list->as.array.items[1].as.buffer.data, samples, sizeof(samples));
    assert_true(decoded.as.map.items[1].value.as.boolean);
    sulfur_embed_value retained = {0};
    assert_int_equal(sulfur_embed_value_retain(list, &retained), SULFUR_STATUS_SUCCESS);
    sulfur_embed_value_release(&decoded);
    assert_string_equal(retained.as.array.items[0].as.string.data, "text");
    sulfur_embed_value_release(&retained);
    assert_int_equal(sulfur_embed_value_encode_with_limits(&map, NULL, NULL, 0U, &size), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_embed_value_decode_with_limits(plain, size, NULL, &decoded), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_embed_value_encode(&map, plain, 1U, &size), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(size, limited);
    free(plain);
    free(bytes);

    sulfur_embed_value *nulls = calloc(4096U, sizeof(*nulls));
    assert_non_null(nulls);
    sulfur_embed_value array = {.kind = SULFUR_EMBED_ARRAY, .as.array = {nulls, 4096U}};
    assert_int_equal(sulfur_embed_value_encode(&array, NULL, 0U, &size), SULFUR_STATUS_SUCCESS);
    const sulfur_embed_value_limits sandboxed = {SULFUR_EXECUTION_SANDBOX_VALUE_NODES,
        SULFUR_EXECUTION_SANDBOX_VALUE_DEPTH, SULFUR_EMBED_PORTABLE_MAX_BYTES, SULFUR_EMBED_PORTABLE_MAX_DECODED_BYTES};
    assert_int_equal(sulfur_embed_value_encode_with_limits(&array, &sandboxed, NULL, 0U, &size),
        SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(size, 0U);
    assert_int_equal(encode_copy(&array, &limits, &bytes, &size), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_value_decode(bytes, size, &decoded), SULFUR_STATUS_SUCCESS);
    assert_int_equal(decoded.as.array.count, 4096U);
    sulfur_embed_value_release(&decoded);
    assert_int_equal(sulfur_embed_value_decode_with_limits(bytes, size, &sandboxed, &decoded), SULFUR_STATUS_INVALID_RANGE);
    free(bytes);
    free(nulls);

    sulfur_embed_value *chain = nested_arrays(65U);
    assert_int_equal(sulfur_embed_value_encode(&chain[1], NULL, 0U, &size), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_value_encode(&chain[0], NULL, 0U, &size), SULFUR_STATUS_INVALID_RANGE);
    free(chain);

    unsigned char oversized[1] = {0};
    assert_int_equal(sulfur_embed_value_decode(oversized, SULFUR_EMBED_PORTABLE_MAX_BYTES + 1U, &decoded),
        SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_embed_value_decode(oversized, 0U, &decoded), SULFUR_STATUS_INVALID_ARGUMENT);
    const sulfur_embed_value runtime = {.kind = SULFUR_EMBED_RUNTIME_OBJECT};
    assert_int_equal(sulfur_embed_value_encode(&runtime, NULL, 0U, &size), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_value_limits_independent(void **unused)
{
    (void)unused;
    const sulfur_embed_value_limits base = defaults();
    sulfur_embed_value items[10] = {0};
    for (size_t i = 0U; i < 10U; ++i) {
        items[i] = (sulfur_embed_value){.kind = SULFUR_EMBED_STRING, .as.string = {"abcdef", 6U}};
    }
    const sulfur_embed_value array = {.kind = SULFUR_EMBED_ARRAY, .as.array = {items, 10U}};
    unsigned char *bytes = NULL;
    size_t size = 0U;
    assert_int_equal(encode_copy(&array, &base, &bytes, &size), SULFUR_STATUS_SUCCESS);
    sulfur_embed_value decoded = {0};

    sulfur_embed_value_limits limits = base;
    limits.max_nodes = 11U;
    assert_int_equal(sulfur_embed_value_encode_with_limits(&array, &limits, NULL, 0U, &size), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_value_decode_with_limits(bytes, size, &limits, &decoded), SULFUR_STATUS_SUCCESS);
    sulfur_embed_value_release(&decoded);
    limits.max_nodes = 10U;
    assert_int_equal(sulfur_embed_value_encode_with_limits(&array, &limits, NULL, 0U, &size), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_embed_value_decode_with_limits(bytes, 1U + 4U + 10U * 11U, &limits, &decoded),
        SULFUR_STATUS_INVALID_RANGE);
    size = 1U + 4U + 10U * 11U;

    limits = base;
    limits.max_depth = 2U;
    assert_int_equal(sulfur_embed_value_decode_with_limits(bytes, size, &limits, &decoded), SULFUR_STATUS_SUCCESS);
    sulfur_embed_value_release(&decoded);
    limits.max_depth = 1U;
    assert_int_equal(sulfur_embed_value_encode_with_limits(&array, &limits, NULL, 0U, &size), SULFUR_STATUS_INVALID_RANGE);
    size = 1U + 4U + 10U * 11U;
    assert_int_equal(sulfur_embed_value_decode_with_limits(bytes, size, &limits, &decoded), SULFUR_STATUS_INVALID_RANGE);
    const sulfur_embed_value scalar = {.kind = SULFUR_EMBED_U64, .as.u64 = 7U};
    assert_int_equal(sulfur_embed_value_encode_with_limits(&scalar, &limits, NULL, 0U, &size), SULFUR_STATUS_SUCCESS);
    limits.max_depth = 0U;
    assert_int_equal(sulfur_embed_value_encode_with_limits(&scalar, &limits, NULL, 0U, &size), SULFUR_STATUS_INVALID_RANGE);
    size = 1U + 4U + 10U * 11U;

    limits = base;
    limits.max_encoded_bytes = size;
    assert_int_equal(sulfur_embed_value_decode_with_limits(bytes, size, &limits, &decoded), SULFUR_STATUS_SUCCESS);
    sulfur_embed_value_release(&decoded);
    limits.max_encoded_bytes = size - 1U;
    assert_int_equal(sulfur_embed_value_encode_with_limits(&array, &limits, NULL, 0U, &size), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(size, 0U);
    size = 1U + 4U + 10U * 11U;
    assert_int_equal(sulfur_embed_value_decode_with_limits(bytes, size, &limits, &decoded), SULFUR_STATUS_INVALID_RANGE);

    limits = base;
    size_t lower = 0U, upper = 1U << 20;
    while (lower + 1U < upper) {
        limits.max_decoded_bytes = lower + (upper - lower) / 2U;
        const sulfur_status status = sulfur_embed_value_decode_with_limits(bytes, size, &limits, &decoded);
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_embed_value_release(&decoded);
            upper = limits.max_decoded_bytes;
        } else {
            assert_int_equal(status, SULFUR_STATUS_INVALID_RANGE);
            lower = limits.max_decoded_bytes;
        }
    }
    assert_true(upper >= 10U * sizeof(sulfur_embed_value) + 10U * 7U);
    assert_true(upper <= 10U * sizeof(sulfur_embed_value) + 10U * 7U + alignof(sulfur_embed_value));
    limits.max_decoded_bytes = upper - 1U;
    assert_int_equal(sulfur_embed_value_decode_with_limits(bytes, size, &limits, &decoded), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_embed_value_encode_with_limits(&array, &limits, NULL, 0U, &size), SULFUR_STATUS_SUCCESS);
    free(bytes);
}

static void test_value_limits_large(void **unused)
{
    (void)unused;
    const size_t count = 1000000U;
    sulfur_embed_value *numbers = malloc(count * sizeof(*numbers));
    assert_non_null(numbers);
    for (size_t i = 0U; i < count; ++i) {
        numbers[i] = (sulfur_embed_value){.kind = SULFUR_EMBED_I64, .as.i64 = (int64_t)i * 3};
    }
    const sulfur_embed_value array = {.kind = SULFUR_EMBED_ARRAY, .as.array = {numbers, count}};
    sulfur_embed_value_limits limits = defaults();
    size_t size = 0U;
    limits.max_nodes = count;
    assert_int_equal(sulfur_embed_value_encode_with_limits(&array, &limits, NULL, 0U, &size), SULFUR_STATUS_INVALID_RANGE);
    limits.max_nodes = count + 1U;
    unsigned char *bytes = NULL;
    assert_int_equal(encode_copy(&array, &limits, &bytes, &size), SULFUR_STATUS_SUCCESS);
    assert_int_equal(size, 1U + 4U + count * 9U);
    sulfur_embed_value decoded = {0};
    limits.max_decoded_bytes = count * sizeof(sulfur_embed_value) - 1U;
    assert_int_equal(sulfur_embed_value_decode_with_limits(bytes, size, &limits, &decoded), SULFUR_STATUS_INVALID_RANGE);
    limits.max_decoded_bytes = count * sizeof(sulfur_embed_value);
    assert_int_equal(sulfur_embed_value_decode_with_limits(bytes, size, &limits, &decoded), SULFUR_STATUS_SUCCESS);
    sulfur_embed_value_release(&decoded);
    assert_int_equal(sulfur_embed_value_decode(bytes, size, &decoded), SULFUR_STATUS_SUCCESS);
    assert_int_equal(decoded.as.array.count, count);
    for (size_t i = 0U; i < count; ++i) {
        assert_int_equal(decoded.as.array.items[i].as.i64, (int64_t)i * 3);
    }
    sulfur_embed_value_release(&decoded);
    free(bytes);
    free(numbers);

    const size_t entries = 200000U;
    sulfur_embed_pair *pairs = malloc(entries * sizeof(*pairs));
    char (*keys)[8] = malloc(entries * sizeof(*keys));
    sulfur_embed_value (*points)[2] = malloc(entries * sizeof(*points));
    assert_true(pairs != NULL && keys != NULL && points != NULL);
    for (size_t i = 0U; i < entries; ++i) {
        snprintf(keys[i], sizeof(keys[i]), "%06zu", i);
        points[i][0] = (sulfur_embed_value){.kind = SULFUR_EMBED_F64, .as.f64 = (double)i};
        points[i][1] = (sulfur_embed_value){.kind = SULFUR_EMBED_U64, .as.u64 = i};
        pairs[i] = (sulfur_embed_pair){keys[i], 6U, {.kind = SULFUR_EMBED_ARRAY, .as.array = {points[i], 2U}}};
    }
    const sulfur_embed_value map = {.kind = SULFUR_EMBED_MAP, .as.map = {pairs, entries}};
    limits = defaults();
    limits.max_nodes = 1U + entries * 3U;
    limits.max_decoded_bytes = SIZE_MAX;
    assert_int_equal(encode_copy(&map, &limits, &bytes, &size), SULFUR_STATUS_SUCCESS);
    assert_true(size > SULFUR_EMBED_PORTABLE_MAX_BYTES / 4U);
    assert_int_equal(sulfur_embed_value_decode_with_limits(bytes, size, &limits, &decoded), SULFUR_STATUS_SUCCESS);
    assert_int_equal(decoded.as.map.count, entries);
    assert_string_equal(decoded.as.map.items[123456].key, "123456");
    assert_int_equal(decoded.as.map.items[123456].value.as.array.items[1].as.u64, 123456U);
    sulfur_embed_value_release(&decoded);
    limits.max_nodes -= 1U;
    assert_int_equal(sulfur_embed_value_decode_with_limits(bytes, size, &limits, &decoded), SULFUR_STATUS_INVALID_RANGE);
    free(bytes);
    free(points);
    free(keys);
    free(pairs);

    const size_t text_size = 20U * 1024U * 1024U;
    char *text = malloc(text_size);
    assert_non_null(text);
    memset(text, 'x', text_size);
    text[text_size - 1U] = 'y';
    const sulfur_embed_value string = {.kind = SULFUR_EMBED_STRING, .as.string = {text, text_size}};
    assert_int_equal(sulfur_embed_value_encode(&string, NULL, 0U, &size), SULFUR_STATUS_INVALID_RANGE);
    limits = defaults();
    limits.max_encoded_bytes = 32U * 1024U * 1024U;
    limits.max_decoded_bytes = 32U * 1024U * 1024U;
    assert_int_equal(encode_copy(&string, &limits, &bytes, &size), SULFUR_STATUS_SUCCESS);
    assert_int_equal(size, 1U + 4U + text_size);
    assert_int_equal(sulfur_embed_value_decode(bytes, size, &decoded), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_embed_value_decode_with_limits(bytes, size, &limits, &decoded), SULFUR_STATUS_SUCCESS);
    assert_int_equal(decoded.as.string.size, text_size);
    assert_int_equal(decoded.as.string.data[text_size - 1U], 'y');
    assert_int_equal(decoded.as.string.data[text_size], '\0');
    sulfur_embed_value_release(&decoded);
    limits.max_decoded_bytes = text_size;
    assert_int_equal(sulfur_embed_value_decode_with_limits(bytes, size, &limits, &decoded), SULFUR_STATUS_INVALID_RANGE);
    free(bytes);
    free(text);
}

static void test_value_limits_depth(void **unused)
{
    (void)unused;
    const size_t depth = 100000U;
    sulfur_embed_value *chain = nested_arrays(depth);
    sulfur_embed_value_limits limits = defaults();
    limits.max_depth = depth;
    limits.max_nodes = depth;
    limits.max_decoded_bytes = SIZE_MAX;
    unsigned char *bytes = NULL;
    size_t size = 0U;
    assert_int_equal(encode_copy(&chain[0], &limits, &bytes, &size), SULFUR_STATUS_SUCCESS);
    sulfur_embed_value decoded = {0};
    assert_int_equal(sulfur_embed_value_decode_with_limits(bytes, size, &limits, &decoded), SULFUR_STATUS_SUCCESS);
    assert_int_equal(decoded_depth(&decoded), depth);
    sulfur_embed_value_release(&decoded);
    limits.max_depth = depth - 1U;
    assert_int_equal(sulfur_embed_value_encode_with_limits(&chain[0], &limits, NULL, 0U, &size), SULFUR_STATUS_INVALID_RANGE);
    size = 1U + (depth - 1U) * 5U + 8U;
    assert_int_equal(sulfur_embed_value_decode_with_limits(bytes, size, &limits, &decoded), SULFUR_STATUS_INVALID_RANGE);
    sulfur_embed_value retained = {0};
    limits.max_depth = depth;
    assert_int_equal(sulfur_embed_value_retain_with_limits(&chain[0], &limits, &retained), SULFUR_STATUS_SUCCESS);
    assert_int_equal(decoded_depth(&retained), depth);
    sulfur_embed_value copy = {0};
    assert_int_equal(sulfur_embed_value_retain(&retained.as.array.items[0], &copy), SULFUR_STATUS_SUCCESS);
    sulfur_embed_value_release(&retained);
    assert_int_equal(decoded_depth(&copy), depth - 1U);
    sulfur_embed_value_release(&copy);
    limits.max_depth = depth - 1U;
    assert_int_equal(sulfur_embed_value_retain_with_limits(&chain[0], &limits, &retained), SULFUR_STATUS_INVALID_RANGE);
    assert_null(retained.owner);
    assert_true(sulfur_embed_state_portable(&chain[0]));
    /* Unlimited retain deep-copies a borrowed chain without recursion and releases it the same way. */
    sulfur_embed_value unlimited = {0};
    assert_int_equal(sulfur_embed_value_retain(&chain[0], &unlimited), SULFUR_STATUS_SUCCESS);
    assert_non_null(unlimited.owner);
    assert_true(unlimited.as.array.items != chain[0].as.array.items);
    assert_int_equal(decoded_depth(&unlimited), depth);
    sulfur_embed_value shared = {0};
    assert_int_equal(sulfur_embed_value_retain(&unlimited.as.array.items[0], &shared), SULFUR_STATUS_SUCCESS);
    sulfur_embed_value_release(&unlimited);
    assert_int_equal(decoded_depth(&shared), depth - 1U);
    sulfur_embed_value_release(&shared);
    free(bytes);
    free(chain);
}

static void test_value_limits_malformed(void **unused)
{
    (void)unused;
    sulfur_embed_value_limits open = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
    const sulfur_embed_value_limits base = defaults();
    static const unsigned char truncated[] = {SULFUR_EMBED_I64, 1, 2, 3};
    static const unsigned char trailing[] = {SULFUR_EMBED_NULL, 0};
    static const unsigned char kind[] = {SULFUR_EMBED_RUNTIME_OBJECT};
    static const unsigned char callable[] = {SULFUR_EMBED_CALLABLE, 0, 0, 0, 0};
    static const unsigned char boolean[] = {SULFUR_EMBED_BOOL, 2};
    static const unsigned char huge_array[] = {SULFUR_EMBED_ARRAY, 0xff, 0xff, 0xff, 0xff, SULFUR_EMBED_NULL};
    static const unsigned char huge_map[] = {SULFUR_EMBED_MAP, 0xff, 0xff, 0xff, 0x7f, 0, 0, 0, 0, SULFUR_EMBED_NULL};
    static const unsigned char long_string[] = {SULFUR_EMBED_STRING, 0xff, 0xff, 0xff, 0xff, 'a'};
    static const unsigned char short_items[] = {SULFUR_EMBED_ARRAY, 3, 0, 0, 0, SULFUR_EMBED_NULL, SULFUR_EMBED_NULL};
    static const unsigned char bad_element[] = {SULFUR_EMBED_BUFFER, 10, 1, 0, 0, 0, 0, 0};
    static const unsigned char bad_order[] = {SULFUR_EMBED_BUFFER, 0, 0, 0, 0, 0, 0, 0};
    static const unsigned char dimensions[] = {SULFUR_EMBED_BUFFER, 0, 1, 33};
    static const unsigned char mismatch[] = {SULFUR_EMBED_BUFFER, SULFUR_EMBED_U16_ELEMENT, 1, 1,
        3, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 1, 2};
    static const unsigned char overflow[] = {SULFUR_EMBED_BUFFER, SULFUR_EMBED_U64_ELEMENT, 1, 2,
        0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f, 0, 0, 0, 0};
    const struct { const unsigned char *data; size_t size; } inputs[] = {
        {truncated, sizeof(truncated)}, {trailing, sizeof(trailing)}, {kind, sizeof(kind)},
        {callable, sizeof(callable)}, {boolean, sizeof(boolean)}, {huge_array, sizeof(huge_array)},
        {huge_map, sizeof(huge_map)}, {long_string, sizeof(long_string)}, {short_items, sizeof(short_items)},
        {bad_element, sizeof(bad_element)}, {bad_order, sizeof(bad_order)}, {dimensions, sizeof(dimensions)},
        {mismatch, sizeof(mismatch)}, {overflow, sizeof(overflow)},
    };
    for (size_t i = 0U; i < sizeof(inputs) / sizeof(inputs[0]); ++i) {
        sulfur_embed_value decoded = {0};
        assert_int_equal(sulfur_embed_value_decode_with_limits(inputs[i].data, inputs[i].size, &base, &decoded),
            SULFUR_STATUS_INVALID_PROGRAM);
        assert_int_equal(sulfur_embed_value_decode_with_limits(inputs[i].data, inputs[i].size, &open, &decoded),
            SULFUR_STATUS_INVALID_PROGRAM);
        assert_int_equal(decoded.kind, SULFUR_EMBED_NULL);
        assert_null(decoded.owner);
    }
    sulfur_embed_value decoded = {0};
    assert_int_equal(sulfur_embed_value_decode_with_limits(trailing, 0U, &open, &decoded), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_embed_value_decode_with_limits(NULL, 1U, &open, &decoded), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_embed_value_decode_with_limits(trailing, 1U, &open, &decoded), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_value_decode_with_limits(trailing, 1U, &open, &decoded), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_embed_value_release(&decoded);

    open.max_decoded_bytes = 0U;
    static const unsigned char empty[] = {SULFUR_EMBED_ARRAY, 0, 0, 0, 0};
    assert_int_equal(sulfur_embed_value_decode_with_limits(empty, sizeof(empty), &open, &decoded), SULFUR_STATUS_SUCCESS);
    sulfur_embed_value_release(&decoded);
    static const unsigned char text[] = {SULFUR_EMBED_STRING, 0, 0, 0, 0};
    assert_int_equal(sulfur_embed_value_decode_with_limits(text, sizeof(text), &open, &decoded), SULFUR_STATUS_INVALID_RANGE);
}

static void test_value_limits_overflow(void **unused)
{
    (void)unused;
    const sulfur_embed_value_limits open = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
    const sulfur_embed_value item = {0};
    size_t size = 0U;
    if (SIZE_MAX > UINT32_MAX) {
        const sulfur_embed_value array = {.kind = SULFUR_EMBED_ARRAY,
            .as.array = {&item, (size_t)UINT32_MAX + 1U}};
        assert_int_equal(sulfur_embed_value_encode_with_limits(&array, &open, NULL, 0U, &size), SULFUR_STATUS_INVALID_RANGE);
        const sulfur_embed_value bytes = {.kind = SULFUR_EMBED_BYTES, .as.bytes = {&item, (size_t)UINT32_MAX + 1U}};
        assert_int_equal(sulfur_embed_value_encode_with_limits(&bytes, &open, NULL, 0U, &size), SULFUR_STATUS_INVALID_RANGE);
    }
    const sulfur_embed_value missing = {.kind = SULFUR_EMBED_MAP, .as.map = {NULL, 2U}};
    assert_int_equal(sulfur_embed_value_encode_with_limits(&missing, &open, NULL, 0U, &size), SULFUR_STATUS_INVALID_ARGUMENT);
    const size_t shape[] = {SIZE_MAX / 2U, 4U};
    const sulfur_embed_value buffer = {.kind = SULFUR_EMBED_BUFFER, .as.buffer = {.data = (void *)&item,
        .size = sizeof(item), .element = SULFUR_EMBED_U8_ELEMENT, .dimensions = 2U, .shape = shape}};
    assert_int_equal(sulfur_embed_value_encode_with_limits(&buffer, &open, NULL, 0U, &size), SULFUR_STATUS_INVALID_RANGE);

    const sulfur_embed_value small = {.kind = SULFUR_EMBED_STRING, .as.string = {"tiny", 4U}};
    unsigned char *bytes = NULL;
    assert_int_equal(encode_copy(&small, &open, &bytes, &size), SULFUR_STATUS_SUCCESS);
    assert_int_equal(size, 9U);
    sulfur_embed_value decoded = {0};
    assert_int_equal(sulfur_embed_value_decode_with_limits(bytes, size, &open, &decoded), SULFUR_STATUS_SUCCESS);
    assert_string_equal(decoded.as.string.data, "tiny");
    sulfur_embed_value_release(&decoded);
    sulfur_embed_value_limits budget = open;
    budget.max_decoded_bytes = 4U;
    assert_int_equal(sulfur_embed_value_decode_with_limits(bytes, size, &budget, &decoded), SULFUR_STATUS_INVALID_RANGE);
    budget.max_decoded_bytes = 5U;
    assert_int_equal(sulfur_embed_value_decode_with_limits(bytes, size, &budget, &decoded), SULFUR_STATUS_SUCCESS);
    sulfur_embed_value_release(&decoded);
    free(bytes);
}

typedef struct limits_worker {
    size_t nodes;
    sulfur_status encoded, decoded;
    size_t count;
} limits_worker;

static int run_limits_worker(void *user)
{
    limits_worker *worker = user;
    const size_t count = 5000U;
    sulfur_embed_value *items = malloc(count * sizeof(*items));
    if (items == NULL) {
        return 1;
    }
    for (size_t i = 0U; i < count; ++i) {
        items[i] = (sulfur_embed_value){.kind = SULFUR_EMBED_U64, .as.u64 = i};
    }
    const sulfur_embed_value array = {.kind = SULFUR_EMBED_ARRAY, .as.array = {items, count}};
    sulfur_embed_value_limits limits = {0};
    sulfur_embed_value_limits_default(&limits);
    limits.max_nodes = worker->nodes;
    size_t size = 0U;
    for (int round = 0; round < 20; ++round) {
        worker->encoded = sulfur_embed_value_encode_with_limits(&array, &limits, NULL, 0U, &size);
        if (worker->encoded != SULFUR_STATUS_SUCCESS) {
            continue;
        }
        unsigned char *bytes = malloc(size);
        if (bytes == NULL) {
            break;
        }
        worker->encoded = sulfur_embed_value_encode_with_limits(&array, &limits, bytes, size, &size);
        sulfur_embed_value decoded = {0};
        worker->decoded = sulfur_embed_value_decode_with_limits(bytes, size, &limits, &decoded);
        worker->count = decoded.as.array.count;
        sulfur_embed_value_release(&decoded);
        free(bytes);
    }
    free(items);
    return 0;
}

static void test_value_limits_concurrent(void **unused)
{
    (void)unused;
    limits_worker workers[4] = {{.nodes = 4096U}, {.nodes = 5001U}, {.nodes = 100U}, {.nodes = 1000000U}};
    thrd_t threads[4];
    for (size_t i = 0U; i < 4U; ++i) {
        assert_int_equal(thrd_create(&threads[i], run_limits_worker, &workers[i]), thrd_success);
    }
    for (size_t i = 0U; i < 4U; ++i) {
        int result = 1;
        assert_int_equal(thrd_join(threads[i], &result), thrd_success);
        assert_int_equal(result, 0);
        const bool allowed = workers[i].nodes > 5000U;
        assert_int_equal(workers[i].encoded, allowed ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_RANGE);
        if (allowed) {
            assert_int_equal(workers[i].decoded, SULFUR_STATUS_SUCCESS);
            assert_int_equal(workers[i].count, 5000U);
        }
    }
}

static void test_value_limits_context(void **unused)
{
    (void)unused;
    fixture test = {0};
    sulfur_embed_value_limits limits = defaults();
    limits.max_nodes = 123456U;
    limits.max_decoded_bytes = 7U;
    sulfur_embed_configuration config = {.policy_user = &test, .value_limits = &limits};
    sulfur_embed_context *context = NULL;
    assert_int_equal(sulfur_embed_context_create(&adapter, &config, &context, NULL), SULFUR_STATUS_SUCCESS);
    assert_non_null(test.value_limits);
    assert_true(test.value_limits != &limits);
    limits.max_nodes = 1U;
    assert_int_equal(test.value_limits->max_nodes, 123456U);
    assert_int_equal(test.value_limits->max_decoded_bytes, 7U);
    assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
    config.value_limits = NULL;
    assert_int_equal(sulfur_embed_context_create(&adapter, &config, &context, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test.value_limits->max_nodes, SULFUR_EMBED_PORTABLE_MAX_NODES);
    assert_int_equal(test.value_limits->max_depth, SULFUR_EMBED_PORTABLE_MAX_DEPTH);
    assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);

    sulfur_embed_value *numbers = calloc(5000U, sizeof(*numbers));
    assert_non_null(numbers);
    const sulfur_embed_pair entries[] = {{"numbers", 7U, {.kind = SULFUR_EMBED_ARRAY, .as.array = {numbers, 5000U}}}};
    const sulfur_embed_value state = {.kind = SULFUR_EMBED_MAP, .as.map = {entries, 1U}};
    size_t size = 0U;
    limits = defaults();
    limits.max_nodes = 5001U;
    assert_int_equal(sulfur_embed_state_encode_with_limits(&state, &limits, NULL, 0U, &size), SULFUR_STATUS_INVALID_RANGE);
    limits.max_nodes = 5002U;
    assert_int_equal(sulfur_embed_state_encode_with_limits(&state, &limits, NULL, 0U, &size), SULFUR_STATUS_SUCCESS);
    unsigned char *bytes = malloc(size);
    assert_non_null(bytes);
    assert_int_equal(sulfur_embed_state_encode(&state, bytes, size, &size), SULFUR_STATUS_SUCCESS);
    sulfur_embed_value decoded = {0};
    limits.max_nodes = 5001U;
    assert_int_equal(sulfur_embed_state_decode_with_limits(bytes, size, &limits, &decoded), SULFUR_STATUS_INVALID_RANGE);
    limits.max_nodes = 5002U;
    assert_int_equal(sulfur_embed_state_decode_with_limits(bytes, size, &limits, &decoded), SULFUR_STATUS_SUCCESS);
    assert_int_equal(decoded.as.map.items[0].value.as.array.count, 5000U);
    sulfur_embed_value_release(&decoded);
    assert_int_equal(sulfur_embed_state_decode_with_limits(bytes, size, NULL, &decoded), SULFUR_STATUS_INVALID_ARGUMENT);
    free(bytes);
    free(numbers);
}

static void test_value_limits_policy(void **unused)
{
    (void)unused;
    sulfur_execution_policy policy = {0};
    sulfur_embed_value_limits limits = {0};
    assert_int_equal(sulfur_execution_policy_value_limits(&policy, &limits), SULFUR_STATUS_SUCCESS);
    assert_int_equal(limits.max_nodes, SULFUR_EMBED_PORTABLE_MAX_NODES);
    assert_int_equal(limits.max_depth, SULFUR_EMBED_PORTABLE_MAX_DEPTH);
    assert_int_equal(limits.max_encoded_bytes, SULFUR_EMBED_PORTABLE_MAX_BYTES);
    assert_int_equal(limits.max_decoded_bytes, SULFUR_EMBED_PORTABLE_MAX_DECODED_BYTES);
    assert_int_equal(sulfur_execution_policy_value_limits(NULL, &limits), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_execution_policy_default(SULFUR_EXECUTION_X3D, &policy), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_execution_policy_value_limits(&policy, &limits), SULFUR_STATUS_SUCCESS);
    assert_int_equal(limits.max_nodes, 4096U);
    assert_int_equal(limits.max_depth, 32U);
    assert_int_equal(sulfur_execution_policy_default(SULFUR_EXECUTION_GAME_MOD, &policy), SULFUR_STATUS_SUCCESS);
    assert_int_equal(policy.limits.values.max_nodes, 4096U);

    assert_int_equal(sulfur_execution_policy_default(SULFUR_EXECUTION_SCIENTIFIC, &policy), SULFUR_STATUS_SUCCESS);
    policy.limits.values.max_nodes = 100U;
    policy.limits.values.max_decoded_bytes = 1U << 30;
    fixture test = {0};
    sulfur_embed_value_limits requested = defaults();
    requested.max_nodes = 1000U;
    sulfur_embed_configuration config = {.policy_user = &test, .value_limits = &requested, .execution_policy = &policy};
    sulfur_embed_context *context = NULL;
    assert_int_equal(sulfur_embed_context_create(&adapter, &config, &context, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test.value_limits->max_nodes, 100U);
    assert_int_equal(test.value_limits->max_depth, SULFUR_EMBED_PORTABLE_MAX_DEPTH);
    assert_int_equal(test.value_limits->max_decoded_bytes, SULFUR_EMBED_PORTABLE_MAX_DECODED_BYTES);
    assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
    requested.max_nodes = 10U;
    assert_int_equal(sulfur_embed_context_create(&adapter, &config, &context, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test.value_limits->max_nodes, 10U);
    assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
}

static void test_value_retain_limits(void **unused)
{
    (void)unused;
    const sulfur_embed_value items[] = {
        {.kind = SULFUR_EMBED_STRING, .as.string = {"abc", 3U}},
        {.kind = SULFUR_EMBED_I64, .as.i64 = 5},
    };
    const sulfur_embed_pair entries[] = {{"list", 4U, {.kind = SULFUR_EMBED_ARRAY, .as.array = {items, 2U}}}};
    const sulfur_embed_value map = {.kind = SULFUR_EMBED_MAP, .as.map = {entries, 1U}};
    sulfur_embed_value_limits limits = defaults();
    sulfur_embed_value retained = {0};
    limits.max_nodes = 4U;
    assert_int_equal(sulfur_embed_value_retain_with_limits(&map, &limits, &retained), SULFUR_STATUS_SUCCESS);
    assert_string_equal(retained.as.map.items[0].value.as.array.items[0].as.string.data, "abc");
    limits.max_nodes = 1U;
    sulfur_embed_value shared = {0};
    assert_int_equal(sulfur_embed_value_retain_with_limits(&retained, &limits, &shared), SULFUR_STATUS_SUCCESS);
    sulfur_embed_value_release(&shared);
    limits.max_nodes = 3U;
    sulfur_embed_value rejected = {0};
    assert_int_equal(sulfur_embed_value_retain_with_limits(&map, &limits, &rejected), SULFUR_STATUS_INVALID_RANGE);
    assert_null(rejected.owner);
    limits = defaults();
    limits.max_depth = 2U;
    assert_int_equal(sulfur_embed_value_retain_with_limits(&map, &limits, &rejected), SULFUR_STATUS_INVALID_RANGE);
    limits = defaults();
    limits.max_decoded_bytes = sizeof(sulfur_embed_pair) + 5U + 2U * sizeof(sulfur_embed_value) + 4U;
    assert_int_equal(sulfur_embed_value_retain_with_limits(&map, &limits, &shared), SULFUR_STATUS_SUCCESS);
    sulfur_embed_value_release(&shared);
    limits.max_decoded_bytes -= 1U;
    assert_int_equal(sulfur_embed_value_retain_with_limits(&map, &limits, &rejected), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_embed_value_retain_with_limits(&map, NULL, &rejected), SULFUR_STATUS_INVALID_ARGUMENT);
    const sulfur_embed_value missing = {.kind = SULFUR_EMBED_ARRAY, .as.array = {NULL, 1U}};
    assert_int_equal(sulfur_embed_value_retain(&missing, &rejected), SULFUR_STATUS_INVALID_ARGUMENT);

    unsigned char *bytes = NULL;
    size_t size = 0U;
    assert_int_equal(encode_copy(&map, &limits, &bytes, &size), SULFUR_STATUS_SUCCESS);
    sulfur_embed_value decoded = {0};
    assert_int_equal(sulfur_embed_value_decode(bytes, size, &decoded), SULFUR_STATUS_SUCCESS);
    sulfur_embed_value inner = {0};
    assert_int_equal(sulfur_embed_value_retain(&decoded.as.map.items[0].value, &inner), SULFUR_STATUS_SUCCESS);
    sulfur_embed_value_release(&decoded);
    assert_string_equal(inner.as.array.items[0].as.string.data, "abc");
    sulfur_embed_value_release(&inner);
    sulfur_embed_value_release(&retained);
    free(bytes);
}

static void test_value_limits_allocation_failures(void **unused)
{
    (void)unused;
#ifdef __linux__
    sulfur_embed_value *chain = nested_arrays(SULFUR_EMBED_PORTABLE_MAX_DEPTH + 8U);
    chain[3] = (sulfur_embed_value){.kind = SULFUR_EMBED_MAP, .as.map = {NULL, 0U}};
    const sulfur_embed_pair entry = {"key", 3U, {.kind = SULFUR_EMBED_ARRAY, .as.array = {&chain[4], 1U}}};
    chain[3].as.map.items = &entry;
    chain[3].as.map.count = 1U;
    sulfur_embed_value_limits limits = defaults();
    limits.max_depth = SIZE_MAX;
    unsigned char *bytes = NULL;
    size_t size = 0U;
    sulfur_status status = SULFUR_STATUS_ALLOCATION_FAILED;
    for (size_t failure = 0U; status == SULFUR_STATUS_ALLOCATION_FAILED; ++failure) {
        allocations_until_failure = failure;
        status = sulfur_embed_value_encode_with_limits(&chain[0], &limits, NULL, 0U, &size);
        allocations_until_failure = SIZE_MAX;
        assert_true(status == SULFUR_STATUS_SUCCESS || status == SULFUR_STATUS_ALLOCATION_FAILED);
    }
    assert_int_equal(encode_copy(&chain[0], &limits, &bytes, &size), SULFUR_STATUS_SUCCESS);
    status = SULFUR_STATUS_ALLOCATION_FAILED;
    size_t attempts = 0U;
    for (size_t failure = 0U; status == SULFUR_STATUS_ALLOCATION_FAILED; ++failure, ++attempts) {
        sulfur_embed_value decoded = {0};
        allocations_until_failure = failure;
        status = sulfur_embed_value_decode_with_limits(bytes, size, &limits, &decoded);
        allocations_until_failure = SIZE_MAX;
        assert_true(status == SULFUR_STATUS_SUCCESS || status == SULFUR_STATUS_ALLOCATION_FAILED);
        assert_true(status == SULFUR_STATUS_SUCCESS || decoded.owner == NULL);
        sulfur_embed_value_release(&decoded);
    }
    assert_true(attempts > 1U);
    status = SULFUR_STATUS_ALLOCATION_FAILED;
    attempts = 0U;
    for (size_t failure = 0U; status == SULFUR_STATUS_ALLOCATION_FAILED; ++failure, ++attempts) {
        sulfur_embed_value retained = {0};
        allocations_until_failure = failure;
        status = sulfur_embed_value_retain_with_limits(&chain[0], &limits, &retained);
        allocations_until_failure = SIZE_MAX;
        assert_true(status == SULFUR_STATUS_SUCCESS || status == SULFUR_STATUS_ALLOCATION_FAILED);
        assert_true(status == SULFUR_STATUS_SUCCESS || retained.owner == NULL);
        sulfur_embed_value_release(&retained);
    }
    assert_true(attempts > 100U);
    free(bytes);
    free(chain);
#endif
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
    sulfur_embed_configuration config = {.allow_binding = allow_binding, .policy_user = &test};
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
    sulfur_embed_configuration config = {.execution_policy = &policy, .policy_user = &test, .allow_binding = allow_binding};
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
    grants[1].identity = 0;
    assert_int_equal(sulfur_execution_policy_validate(&policy), SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_execution_policy_allows(&policy, SULFUR_EXECUTION_SCENE, NULL, 3));
    grants[1].access = SULFUR_EXECUTION_RESOURCE;
    assert_int_equal(sulfur_execution_policy_validate(&policy), SULFUR_STATUS_INVALID_ARGUMENT);
    grants[1] = (sulfur_execution_grant){.access = SULFUR_EXECUTION_SCENE, .identity = 3};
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
        cmocka_unit_test(test_value_limits_defaults), cmocka_unit_test(test_value_limits_independent),
        cmocka_unit_test(test_value_limits_large), cmocka_unit_test(test_value_limits_depth),
        cmocka_unit_test(test_value_limits_malformed), cmocka_unit_test(test_value_limits_overflow),
        cmocka_unit_test(test_value_limits_concurrent), cmocka_unit_test(test_value_limits_context),
        cmocka_unit_test(test_value_limits_policy), cmocka_unit_test(test_value_retain_limits),
        cmocka_unit_test(test_value_limits_allocation_failures),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
