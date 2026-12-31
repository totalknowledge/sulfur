#include <Python.h>
#include <marshal.h>

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/embed/binding.h>
#include <sulfur/embed/javascript.h>
#include <sulfur/embed/python.h>
#include <sulfur/embed/runtime.h>
#include <sulfur/format/asset.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wpedantic"
#include <quickjs.h>
#pragma GCC diagnostic pop

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>

#include "tests/support/posix.h"

typedef struct fixture {
    sulfur_embed_context *context;
    const sulfur_embed_native_class *type;
    atomic_bool entered;
    unsigned objects;
    unsigned releases;
} fixture;

static sulfur_status evaluate(sulfur_embed_context *context, const char *source,
    bool expression, sulfur_embed_value *result)
{
    const sulfur_embed_request request = {
        .operation = SULFUR_EMBED_EVALUATE, .as.evaluate = {source, strlen(source), "test-script", expression},
    };
    return sulfur_embed_execute(context, &request, result);
}

static void expect(sulfur_embed_context *context, sulfur_status status)
{
    if (status != SULFUR_STATUS_SUCCESS) {
        const sulfur_embed_diagnostic *error = sulfur_embed_last_diagnostic(context);
        print_error("adapter: %d %s\n%s\n", status, error->message, error->detail);
    }
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
}

static sulfur_embed_context *open_context(const sulfur_embed_adapter *adapter, const sulfur_embed_configuration *config)
{
    sulfur_embed_context *context = NULL;
    sulfur_embed_diagnostic diagnostic = {0};
    sulfur_status status = sulfur_embed_context_create(adapter, config, &context, &diagnostic);
    if (status != SULFUR_STATUS_SUCCESS) {
        print_error("create: %d %s\n", status, diagnostic.message);
    }
    assert_int_equal(status, SULFUR_STATUS_SUCCESS);
    expect(context, sulfur_embed_context_initialize(context));
    return context;
}

static sulfur_status add(sulfur_embed_context *context, void *object,
    const sulfur_embed_value *args, size_t count, sulfur_embed_value *out,
    sulfur_embed_diagnostic *diagnostic, void *user)
{
    (void)context;
    (void)object;
    (void)user;
    int64_t a = 0, b = 0;
    if (count != 2U || sulfur_embed_value_to_i64(&args[0], &a) != SULFUR_STATUS_SUCCESS ||
        sulfur_embed_value_to_i64(&args[1], &b) != SULFUR_STATUS_SUCCESS ||
        (b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b)) {
        snprintf(diagnostic->message, sizeof(diagnostic->message), "add requires two bounded integers");
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *out = (sulfur_embed_value){.kind = SULFUR_EMBED_I64, .as.i64 = a + b};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status invoke(sulfur_embed_context *context, void *object,
    const sulfur_embed_value *args, size_t count, sulfur_embed_value *out,
    sulfur_embed_diagnostic *diagnostic, void *user)
{
    (void)object;
    (void)diagnostic;
    (void)user;
    if (count != 2U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_embed_request request = {
        .operation = SULFUR_EMBED_CALL, .as.call = {.callable = &args[0], .arguments = &args[1], .count = 1U},
    };
    return sulfur_embed_execute(context, &request, out);
}

static sulfur_status construct(sulfur_embed_context *context, void *object,
    const sulfur_embed_value *args, size_t count, sulfur_embed_value *out,
    sulfur_embed_diagnostic *diagnostic, void *user)
{
    (void)context;
    (void)object;
    (void)diagnostic;
    fixture *test = user;
    int64_t initial = 0;
    if (count != 1U || sulfur_embed_value_to_i64(args, &initial) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    int64_t *counter = malloc(sizeof(*counter));
    if (counter == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *counter = initial;
    sulfur_status status = sulfur_embed_value_native_object(test->type, counter, out);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(counter);
    } else {
        ++test->objects;
    }
    return status;
}

static void destroy_object(void *object, void *user)
{
    --((fixture *)user)->objects;
    free(object);
}

static sulfur_status read_object(sulfur_embed_context *context, void *object,
    const sulfur_embed_value *args, size_t count, sulfur_embed_value *out,
    sulfur_embed_diagnostic *diagnostic, void *user)
{
    (void)context;
    (void)args;
    (void)diagnostic;
    (void)user;
    if (count != 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = (sulfur_embed_value){.kind = SULFUR_EMBED_I64, .as.i64 = *(const int64_t *)object};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status write_object(sulfur_embed_context *context, void *object,
    const sulfur_embed_value *args, size_t count, sulfur_embed_value *out,
    sulfur_embed_diagnostic *diagnostic, void *user)
{
    (void)context;
    (void)out;
    (void)diagnostic;
    (void)user;
    return count == 1U ? sulfur_embed_value_to_i64(args, object) : SULFUR_STATUS_INVALID_ARGUMENT;
}

static sulfur_status signal_entered(sulfur_embed_context *context, void *object,
    const sulfur_embed_value *args, size_t count, sulfur_embed_value *out,
    sulfur_embed_diagnostic *diagnostic, void *user)
{
    (void)context;
    (void)object;
    (void)args;
    (void)count;
    (void)out;
    (void)diagnostic;
    atomic_store(&((fixture *)user)->entered, true);
    return SULFUR_STATUS_SUCCESS;
}

static int request_interrupt(void *user)
{
    fixture *test = user;
    struct timespec interval = {.tv_nsec = 1000000L};
    for (unsigned i = 0U; i < 3000U; ++i) {
        if (atomic_load(&test->entered)) {
            return sulfur_embed_interrupt(test->context) == SULFUR_STATUS_SUCCESS ? 0 : 1;
        }
        thrd_sleep(&interval, NULL);
    }
    return 1;
}

static void release_buffer(void *user)
{
    ++((fixture *)user)->releases;
}

static void test_language(const sulfur_embed_adapter *adapter, bool python)
{
    const sulfur_embed_configuration config = {
        .time_limit_ns = UINT64_C(2000000000), .require_isolated_context = true,
        .require_concurrent_contexts = true,
    };
    sulfur_embed_context *context = open_context(adapter, &config);
    assert_non_null(sulfur_embed_native(context));
    fixture test = {.context = context};
    const sulfur_embed_native_method methods[] = {{.name = "get", .call = read_object}};
    const sulfur_embed_native_property properties[] = {{.name = "value", .get = read_object, .set = write_object}};
    const sulfur_embed_native_class type = {
        .construct = construct, .destroy = destroy_object, .user = &test,
        .methods = methods, .method_count = 1U, .properties = properties, .property_count = 1U,
    };
    test.type = &type;
    const sulfur_embed_binding bindings[] = {
        {.space = "host", .name = "add", .kind = SULFUR_EMBED_BIND_FUNCTION, .as.function = {add, NULL}},
        {.space = "host", .name = "invoke", .kind = SULFUR_EMBED_BIND_FUNCTION, .as.function = {invoke, NULL}},
        {.space = "host", .name = "Counter", .kind = SULFUR_EMBED_BIND_CLASS, .as.native_class = &type},
        {.space = "host", .name = "answer", .kind = SULFUR_EMBED_BIND_CONSTANT,
            .as.constant = {.kind = SULFUR_EMBED_U64, .as.u64 = UINT64_MAX}},
        {.name = "signal", .kind = SULFUR_EMBED_BIND_FUNCTION, .as.function = {signal_entered, &test}},
    };
    expect(context, sulfur_embed_register_bindings(context, bindings, sizeof(bindings) / sizeof(bindings[0])));
    sulfur_embed_value value = {0};
    expect(context, evaluate(context, python ? "def call_host(a, b):\n    return host.add(a, b)\n" :
        "function call_host(a,b) { return host.add(a,b); }", false, NULL));
    const sulfur_embed_value arguments[] = {
        {.kind = SULFUR_EMBED_I64, .as.i64 = 23}, {.kind = SULFUR_EMBED_U64, .as.u64 = 19},
    };
    sulfur_embed_request request = {.operation = SULFUR_EMBED_CALL, .as.call = {"call_host", NULL, arguments, 2U}};
    expect(context, sulfur_embed_execute(context, &request, &value));
    assert_int_equal(value.kind, SULFUR_EMBED_I64);
    assert_int_equal(value.as.i64, 42);
    sulfur_embed_value_release(&value);
    expect(context, evaluate(context, python ? "host.invoke(lambda x: x + 2, 40)" :
        "host.invoke(x => x + 2, 40)", true, &value));
    assert_int_equal(value.as.i64, 42);
    sulfur_embed_value_release(&value);
    expect(context, evaluate(context, "host.answer", true, &value));
    assert_int_equal(value.kind, SULFUR_EMBED_U64);
    assert_int_equal(value.as.u64, UINT64_MAX);
    sulfur_embed_value_release(&value);

    expect(context, evaluate(context, python ? "counter = host.Counter(7)\ncounter.value = 20\n" :
        "var counter = new host.Counter(7); counter.value = 20;", false, NULL));
    expect(context, evaluate(context, "counter.get() + counter.value", true, &value));
    assert_int_equal(value.as.i64, 40);
    sulfur_embed_value_release(&value);
    assert_int_equal(test.objects, 1U);

    size_t shape[] = {2U, 3U};
    double array[] = {0, 1, 2, 3, 4, 5};
    sulfur_embed_value buffer = {
        .kind = SULFUR_EMBED_BUFFER, .as.buffer = {
            .data = array, .size = sizeof array, .element = SULFUR_EMBED_F64_ELEMENT,
            .alignment = alignof(double), .dimensions = python ? 2U : 1U,
            .shape = python ? shape : &shape[1], .writable = true,
        },
    };
    assert_int_equal(sulfur_embed_value_own(&buffer, release_buffer, &test), SULFUR_STATUS_SUCCESS);
    request = (sulfur_embed_request){.operation = SULFUR_EMBED_WRITE, .as.variable = {"vector", &buffer}};
    expect(context, sulfur_embed_execute(context, &request, NULL));
    sulfur_embed_value_release(&buffer);
    assert_int_equal(test.releases, 0U);
    expect(context, evaluate(context, python ? "vector[0, 1] = 12.5\n" : "vector[1] = 12.5;", false, NULL));
    assert_true(array[1] == 12.5);
    expect(context, evaluate(context, "vector", true, &value));
    assert_int_equal(value.kind, SULFUR_EMBED_BUFFER);
    assert_int_equal(value.as.buffer.dimensions, python ? 2U : 1U);
    assert_ptr_equal(value.as.buffer.data, array);
    assert_true(((const double *)value.as.buffer.data)[1] == 12.5);
    sulfur_embed_value_release(&value);

    const char *module = python ? "answer = 77\n" : "export const answer = 77;";
    request = (sulfur_embed_request){.operation = SULFUR_EMBED_LOAD_MODULE, .as.module = {"embedded", module, strlen(module)}};
    expect(context, sulfur_embed_execute(context, &request, NULL));
    if (python) {
        expect(context, evaluate(context, "embedded.answer", true, &value));
    } else {
        const char *imports = "import { answer } from 'embedded'; import { add } from 'host'; globalThis.answer = add(answer, 0);";
        request.as.module.name = "entry";
        request.as.module.source = imports;
        request.as.module.size = strlen(imports);
        expect(context, sulfur_embed_execute(context, &request, NULL));
        expect(context, evaluate(context, "answer", true, &value));
    }
    assert_int_equal(value.as.i64, 77);
    sulfur_embed_value_release(&value);
    assert_int_equal(evaluate(context, "host.add('bad', 1)", true, NULL),
        SULFUR_STATUS_INVALID_PROGRAM);
    assert_non_null(strstr(sulfur_embed_last_diagnostic(context)->message, "add requires two bounded integers"));

    expect(context, evaluate(context, python ? "score = 5\nlabel = 'saved'\nitems = [1, 2.5]\nf = lambda: 1\n" :
        "var score = 5, label = 'saved', items = [1, 2.5], f = () => 1;", false, NULL));
    const char *const persistent[] = {"score", "label", "items", "f"};
    sulfur_embed_value saved = {0}, decoded = {0};
    sulfur_embed_state_report report;
    expect(context, sulfur_embed_state_capture(context, persistent, 4U, &saved, &report));
    assert_int_equal(report.captured, 3U);
    assert_int_equal(report.unsupported, 1U);
    assert_string_equal(report.first_unsupported, "f");
    size_t encoded = 0U;
    assert_int_equal(sulfur_embed_state_encode(&saved, NULL, 0U, &encoded), SULFUR_STATUS_SUCCESS);
    unsigned char *bytes = malloc(encoded);
    assert_non_null(bytes);
    assert_int_equal(sulfur_embed_state_encode(&saved, bytes, encoded, &encoded), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_state_decode(bytes, encoded, &decoded), SULFUR_STATUS_SUCCESS);
    bytes[0] ^= 1U;
    sulfur_embed_value rejected = {0};
    assert_int_equal(sulfur_embed_state_decode(bytes, encoded, &rejected), SULFUR_STATUS_INVALID_ARGUMENT);
    free(bytes);
    expect(context, evaluate(context, python ? "score = 9\nlabel = 'changed'\n" : "score = 9; label = 'changed';",
        false, NULL));
    expect(context, sulfur_embed_state_restore(context, &decoded, &report));
    assert_int_equal(report.restored, 3U);
    expect(context, evaluate(context, python ? "score + len(label) + items[1]" : "score + label.length + items[1]",
        true, &value));
    assert_true((value.kind == SULFUR_EMBED_F64 ? value.as.f64 : (double)value.as.i64) == 12.5);
    sulfur_embed_value_release(&value);
    sulfur_embed_value_release(&decoded);
    sulfur_embed_value_release(&saved);

    expect(context, evaluate(context, python ?
        "config = {'depth': 2, 'tags': ['a', 'b']}\n"
        "class Box:\n    def __init__(self, v):\n        self.v = v\n"
        "box = Box(3)\n"
        "def sulfur_capture_state():\n    return {'box': box.v}\n"
        "def sulfur_restore_state(saved):\n    global box\n    box = Box(saved['box'])\n" :
        "var config = {depth: 2, tags: ['a', 'b']};"
        "class Box { constructor(v) { this.v = v; } }"
        "var box = new Box(3);"
        "function sulfur_capture_state() { return {box: box.v}; }"
        "function sulfur_restore_state(saved) { box = new Box(saved.box); }", false, NULL));
    expect(context, sulfur_embed_state_capture(context, NULL, 0U, &saved, &report));
    assert_int_equal(saved.kind, SULFUR_EMBED_MAP);
    bool found_config = false, found_hook = false, found_score = false;
    for (size_t i = 0; i < saved.as.map.count; ++i) {
        const sulfur_embed_pair *pair = &saved.as.map.items[i];
        found_config |= pair->key_size == 6U && memcmp(pair->key, "config", 6U) == 0 &&
            pair->value.kind == SULFUR_EMBED_MAP;
        found_score |= pair->key_size == 5U && memcmp(pair->key, "score", 5U) == 0;
        found_hook |= pair->key_size == 20U && memcmp(pair->key, "sulfur_capture_state", 20U) == 0;
        assert_false(pair->key_size == 4U && memcmp(pair->key, "host", 4U) == 0);
        assert_false(pair->key_size == 1U && pair->key[0] == 'f');
        assert_false(pair->key_size == 3U && memcmp(pair->key, "box", 3U) == 0);
    }
    assert_true(found_config && found_score && found_hook);
    assert_true(report.unsupported >= 1U);
    expect(context, evaluate(context, python ? "score = 1\nconfig = None\nbox = Box(0)\n" :
        "score = 1; config = null; box = new Box(0);", false, NULL));
    expect(context, sulfur_embed_state_restore(context, &saved, &report));
    assert_int_equal(report.unsupported, 0U);
    expect(context, evaluate(context, python ? "score + config['depth'] + box.v + len(config['tags'])" :
        "score + config.depth + box.v + config.tags.length", true, &value));
    assert_true((value.kind == SULFUR_EMBED_F64 ? value.as.f64 : (double)value.as.i64) == 12.0);
    sulfur_embed_value_release(&value);
    sulfur_embed_value_release(&saved);

    thrd_t worker;
    assert_int_equal(thrd_create(&worker, request_interrupt, &test), thrd_success);
    assert_int_equal(evaluate(context, python ? "signal()\nwhile True:\n    pass\n" :
        "signal(); while (true) {}", false, NULL), SULFUR_STATUS_INVALID_PROGRAM);
    assert_int_equal(sulfur_embed_last_diagnostic(context)->kind, SULFUR_EMBED_ERROR_INTERRUPTED);
    int worker_status = 1;
    assert_int_equal(thrd_join(worker, &worker_status), thrd_success);
    assert_int_equal(worker_status, 0);

    expect(context, evaluate(context, python ? "lambda: 7" : "() => 7", true, &value));
    assert_int_equal(value.kind, SULFUR_EMBED_CALLABLE);
    assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_RESOURCE_BUSY);
    sulfur_embed_value_release(&value);
    assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(test.objects, 0U);
    assert_int_equal(test.releases, 1U);
}

static void test_python(void **unused)
{
    (void)unused;
    test_language(sulfur_embed_python_adapter(), true);
}

static void test_javascript(void **unused)
{
    (void)unused;
    test_language(sulfur_embed_javascript_adapter(), false);
}

static void test_value_budgets(void **unused)
{
    (void)unused;
    const sulfur_embed_adapter *adapters[] = {sulfur_embed_python_adapter(), sulfur_embed_javascript_adapter()};
    const char *large[] = {"list(range(5000))", "Array.from({length: 5000}, (_, i) => i)"};
    const char *deep[] = {"[[[[1]]]]", "[[[[1]]]]"};
    const char *text[] = {"'x' * 1000", "'x'.repeat(1000)"};
    for (size_t i = 0; i < sizeof(adapters) / sizeof(adapters[0]); ++i) {
        sulfur_embed_value_limits limits;
        assert_int_equal(sulfur_embed_value_limits_default(&limits), SULFUR_STATUS_SUCCESS);
        const sulfur_embed_configuration config = {.value_limits = &limits};
        sulfur_embed_context *context = open_context(adapters[i], &config);
        sulfur_embed_value value = {0};
        expect(context, evaluate(context, large[i], true, &value));
        assert_int_equal(value.as.array.count, 5000U);
        sulfur_embed_value_release(&value);
        expect(context, evaluate(context, deep[i], true, &value));
        sulfur_embed_value_release(&value);
        assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);

        limits.max_nodes = 4096U;
        limits.max_depth = 4U;
        limits.max_decoded_bytes = 512U;
        context = open_context(adapters[i], &config);
        assert_int_equal(evaluate(context, large[i], true, &value), SULFUR_STATUS_INVALID_RANGE);
        assert_int_equal(evaluate(context, deep[i], true, &value), SULFUR_STATUS_INVALID_RANGE);
        expect(context, evaluate(context, "[[[1]]]", true, &value));
        sulfur_embed_value_release(&value);
        assert_int_equal(evaluate(context, text[i], true, &value), SULFUR_STATUS_INVALID_RANGE);
        sulfur_embed_value *items = calloc(5000U, sizeof(*items));
        assert_non_null(items);
        const sulfur_embed_value array = {.kind = SULFUR_EMBED_ARRAY, .as.array = {items, 5000U}};
        const sulfur_embed_request write = {.operation = SULFUR_EMBED_WRITE, .as.variable = {"budget", &array}};
        assert_int_not_equal(sulfur_embed_execute(context, &write, NULL), SULFUR_STATUS_SUCCESS);
        free(items);
        assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
    }
}

static void test_coexistence(void **unused)
{
    (void)unused;
    sulfur_embed_registry *registry = NULL;
    assert_int_equal(sulfur_embed_registry_create(&registry), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_registry_register(registry, sulfur_embed_python_adapter()), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_registry_register(registry, sulfur_embed_javascript_adapter()), SULFUR_STATUS_SUCCESS);
    sulfur_embed_context *a = open_context(sulfur_embed_registry_find(registry, "python"), NULL);
    sulfur_embed_context *b = open_context(sulfur_embed_registry_find(registry, "python"), NULL);
    sulfur_embed_context *c = open_context(sulfur_embed_registry_find(registry, "javascript"), NULL);
    expect(a, evaluate(a, "answer = 4\n", false, NULL));
    expect(b, evaluate(b, "answer = 5\n", false, NULL));
    expect(c, evaluate(c, "var answer = 6; Promise.resolve(2).then(x => {answer += x;});", false, NULL));
    size_t processed = 0U;
    const sulfur_embed_request jobs = {.operation = SULFUR_EMBED_PROCESS_TASKS, .as.tasks = {2U, &processed}};
    assert_int_equal(sulfur_embed_execute(a, &jobs, NULL), SULFUR_STATUS_UNSUPPORTED);
    expect(c, sulfur_embed_execute(c, &jobs, NULL));
    assert_int_equal(processed, 1U);
    const sulfur_embed_request read = {.operation = SULFUR_EMBED_READ, .as.variable.name = "answer"};
    sulfur_embed_value result = {0};
    expect(a, sulfur_embed_execute(a, &read, &result));
    assert_int_equal(result.as.i64, 4);
    expect(b, sulfur_embed_execute(b, &read, &result));
    assert_int_equal(result.as.i64, 5);
    expect(c, sulfur_embed_execute(c, &read, &result));
    assert_int_equal(result.as.i64, 8);
    sulfur_embed_value_release(&result);
    assert_int_equal(sulfur_embed_context_destroy(b), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_context_destroy(c), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_context_destroy(a), SULFUR_STATUS_SUCCESS);
    sulfur_embed_registry_destroy(registry);
}

typedef struct concurrent_run {
    const sulfur_embed_adapter *adapter;
    atomic_uint *ready;
    int64_t expected;
} concurrent_run;

static int run_concurrently(void *user)
{
    concurrent_run *work = user;
    sulfur_embed_context *context = NULL;
    sulfur_status status = sulfur_embed_context_create(work->adapter, NULL, &context, NULL);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_embed_context_initialize(context);
    }
    (void)atomic_fetch_add(work->ready, 1U);
    while (atomic_load(work->ready) != 2U) {
        thrd_yield();
    }
    sulfur_embed_value result = {0};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = evaluate(context, work->expected == 40 ? "38 + 2" : "40 + 2", true, &result);
    }
    bool valid = status == SULFUR_STATUS_SUCCESS && result.kind == SULFUR_EMBED_I64 &&
        result.as.i64 == work->expected;
    sulfur_embed_value_release(&result);
    return sulfur_embed_context_destroy(context) == SULFUR_STATUS_SUCCESS && valid ? 0 : 1;
}

static void test_concurrency(void **unused)
{
    (void)unused;
    const sulfur_embed_adapter *adapters[] = {sulfur_embed_python_adapter(), sulfur_embed_javascript_adapter()};
    for (size_t i = 0U; i < 2U; ++i) {
        atomic_uint ready = 0U;
        concurrent_run tasks[] = {{adapters[i], &ready, 40}, {adapters[i], &ready, 42}};
        thrd_t workers[2];
        assert_int_equal(thrd_create(&workers[0], run_concurrently, &tasks[0]), thrd_success);
        int created = thrd_create(&workers[1], run_concurrently, &tasks[1]);
        if (created != thrd_success) {
            (void)atomic_fetch_add(&ready, 1U);
        }
        int result = 1;
        assert_int_equal(thrd_join(workers[0], &result), thrd_success);
        assert_int_equal(result, 0);
        assert_int_equal(created, thrd_success);
        assert_int_equal(thrd_join(workers[1], &result), thrd_success);
        assert_int_equal(result, 0);
    }
}

static bool allow_module(const char *name, void *user)
{
    (void)user;
    return strcmp(name, "allowed") == 0;
}

static void test_execution_controls(void **unused)
{
    (void)unused;
    const sulfur_embed_adapter *adapters[] = {sulfur_embed_python_adapter(), sulfur_embed_javascript_adapter()};
    for (size_t i = 0U; i < 2U; ++i) {
        sulfur_embed_configuration config = {.time_limit_ns = UINT64_C(10000000)};
        sulfur_embed_context *context = open_context(adapters[i], &config);
        assert_int_equal(evaluate(context, i == 0U ? "while True:\n    pass\n" : "while (true) {}", false, NULL),
            SULFUR_STATUS_INVALID_PROGRAM);
        assert_int_equal(sulfur_embed_last_diagnostic(context)->kind, SULFUR_EMBED_ERROR_TIME_LIMIT);
        assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
    }
    sulfur_embed_configuration config = {.allow_module = allow_module};
    sulfur_embed_context *context = open_context(adapters[1], &config);
    const char *source = "import 'denied';";
    const sulfur_embed_request module = {
        .operation = SULFUR_EMBED_LOAD_MODULE, .as.module = {"allowed", source, strlen(source)},
    };
    assert_int_not_equal(sulfur_embed_execute(context, &module, NULL), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_last_diagnostic(context)->kind, SULFUR_EMBED_ERROR_POLICY);
    assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
}

static sulfur_status resolve_module(const char *source, const char *reference, size_t limit,
    void *user, sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    (void)source;
    (void)location;
    ++*(unsigned *)user;
    assert_string_equal(reference, "embed-test://scripts/main.mjs?version=1");
    static const char script[] = "export const number = 42; globalThis.answer = number;";
    assert_true(limit >= sizeof(script) - 1U);
    *resource = (sulfur_asset_resource){.data = script, .size = sizeof(script) - 1U};
    return SULFUR_STATUS_SUCCESS;
}

static void test_generic_load(void **unused)
{
    (void)unused;
    static const char python[] = "answer = 42\n";
    static const char javascript[] = "globalThis.answer = 42;";
    const struct {
        const char *language, *data;
        size_t size;
    } scripts[] = {{"python", python, sizeof(python) - 1U}, {"javascript", javascript, sizeof(javascript) - 1U}};

    sulfur_embed_context *context = NULL;
    sulfur_embed_diagnostic diagnostic;
    for (size_t i = 0; i < sizeof(scripts) / sizeof(scripts[0]); ++i) {
        assert_int_equal(sulfur_embed_load_memory(scripts[i].language, scripts[i].data, scripts[i].size, NULL,
            &context, &diagnostic), SULFUR_STATUS_SUCCESS);
        sulfur_embed_value result = {0};
        expect(context, evaluate(context, "answer", true, &result));
        assert_int_equal(result.as.i64, 42);
        sulfur_embed_value_release(&result);
        assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
    }

    unsigned resolved = 0;
    assert_int_equal(sulfur_asset_provider_register("embed-test", resolve_module, &resolved), SULFUR_STATUS_SUCCESS);
    const char *location = "embed-test://scripts/main.mjs?version=1";
    const sulfur_execution_policy restricted = {.mode = SULFUR_EXECUTION_RESTRICTED};
    const sulfur_embed_configuration config = {.execution_policy = &restricted};
    assert_int_equal(sulfur_embed_load(location, &config, &context, &diagnostic), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(diagnostic.kind, SULFUR_EMBED_ERROR_POLICY);
    assert_int_equal(resolved, 0);
    assert_null(context);
    assert_int_equal(sulfur_embed_load(location, NULL, &context, &diagnostic), SULFUR_STATUS_SUCCESS);
    assert_int_equal(resolved, 1);
    sulfur_embed_value result = {0};
    expect(context, evaluate(context, "answer", true, &result));
    assert_int_equal(result.as.i64, 42);
    sulfur_embed_value_release(&result);
    assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_asset_provider_unregister("embed-test"), SULFUR_STATUS_SUCCESS);

    assert_int_equal(sulfur_embed_load_memory("javascript", "const ;", 7, NULL, &context, &diagnostic),
        SULFUR_STATUS_INVALID_PROGRAM);
    assert_null(context);
    assert_int_equal(diagnostic.kind, SULFUR_EMBED_ERROR_RUNTIME);
    assert_int_equal(sulfur_embed_context_open("unavailable", NULL, &context, &diagnostic), SULFUR_STATUS_UNSUPPORTED);
    assert_null(context);
}

static void test_artifacts_and_files(void **unused)
{
    (void)unused;
    const sulfur_embed_adapter *adapters[] = {sulfur_embed_python_adapter(), sulfur_embed_javascript_adapter()};
    for (size_t i = 0U; i < 2U; ++i) {
        sulfur_embed_context *context = open_context(adapters[i], NULL);
        const char *source = i == 0U ? "file_value = 19\n" : "globalThis.file_value = 19;";
        char path[1024];
        assert_true(temporary_path(path, sizeof(path), "sulfur-embed-test-XXXXXX"));
        int fd = mkstemp(path);
        assert_true(fd >= 0);
        const long long length = write(fd, source, (unsigned)strlen(source));
        close(fd);
        const sulfur_embed_request file = {.operation = SULFUR_EMBED_LOAD_SOURCE_FILE, .as.file.path = path};
        sulfur_status loaded = sulfur_embed_execute(context, &file, NULL);
        assert_int_equal(unlink(path), 0);
        assert_int_equal(length, strlen(source));
        expect(context, loaded);
        sulfur_embed_value result = {0};
        expect(context, evaluate(context, "file_value", true, &result));
        assert_int_equal(result.as.i64, 19);
        sulfur_embed_value_release(&result);

        sulfur_embed_request artifact = {.operation = SULFUR_EMBED_LOAD_ARTIFACT};
        if (i == 0U) {
            PyThreadState *thread = sulfur_embed_native(context);
            PyEval_AcquireThread(thread);
            PyObject *code = Py_CompileString("40 + 2", "<artifact>", Py_eval_input);
            PyObject *buffer = code == NULL ? NULL : PyMarshal_WriteObjectToString(code, Py_MARSHAL_VERSION);
            Py_XDECREF(code);
            if (buffer != NULL) {
                artifact.as.artifact.data = PyBytes_AS_STRING(buffer);
                artifact.as.artifact.size = (size_t)PyBytes_GET_SIZE(buffer);
            }
            PyEval_ReleaseThread(thread);
            loaded = sulfur_embed_execute(context, &artifact, &result);
            PyEval_AcquireThread(thread);
            Py_XDECREF(buffer);
            PyEval_ReleaseThread(thread);
        } else {
            JSContext *js = sulfur_embed_native(context);
            const char *script = "40 + 2";
            JSValue code = JS_Eval(js, script, strlen(script), "<artifact>", JS_EVAL_FLAG_COMPILE_ONLY);
            size_t size = 0U;
            uint8_t *bytes = JS_IsException(code) ? NULL : JS_WriteObject(js, &size, code, JS_WRITE_OBJ_BYTECODE);
            JS_FreeValue(js, code);
            artifact.as.artifact.data = bytes;
            artifact.as.artifact.size = size;
            loaded = sulfur_embed_execute(context, &artifact, &result);
            js_free(js, bytes);
        }
        expect(context, loaded);
        assert_int_equal(result.as.i64, 42);
        sulfur_embed_value_release(&result);
        assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
    }
}

struct handoff_test {
    sulfur_embed_context *context;
    atomic_bool acquired, finish;
    sulfur_status take, evaluate, release;
    int64_t value;
};

static int acquire_on_worker(void *user)
{
    struct handoff_test *test = user;
    test->take = sulfur_embed_context_acquire_thread(test->context);
    atomic_store(&test->acquired, true);
    while (!atomic_load(&test->finish)) thrd_yield();
    if (test->take == SULFUR_STATUS_SUCCESS) {
        sulfur_embed_value result = {0};
        test->evaluate = evaluate(test->context, "shared + 2", true, &result);
        if (test->evaluate == SULFUR_STATUS_SUCCESS)
            test->evaluate = sulfur_embed_value_to_i64(&result, &test->value);
        sulfur_embed_value_release(&result);
        test->release = sulfur_embed_context_release_thread(test->context);
    }
    return 0;
}

static sulfur_status release_in_binding(sulfur_embed_context *context, void *object,
    const sulfur_embed_value *arguments, size_t count, sulfur_embed_value *result,
    sulfur_embed_diagnostic *diagnostic, void *user)
{
    (void)object;
    (void)arguments;
    (void)count;
    (void)diagnostic;
    (void)user;
    *result = (sulfur_embed_value){.kind = SULFUR_EMBED_BOOL,
        .as.boolean = sulfur_embed_context_release_thread(context) == SULFUR_STATUS_RESOURCE_BUSY};
    return SULFUR_STATUS_SUCCESS;
}

static void test_thread_handoff(void **unused)
{
    (void)unused;
    const sulfur_embed_adapter *adapters[] = {sulfur_embed_python_adapter(), sulfur_embed_javascript_adapter()};
    const sulfur_embed_binding bind = {.name = "try_release", .kind = SULFUR_EMBED_BIND_FUNCTION,
        .as.function.call = release_in_binding};
    for (size_t i = 0; i < 2; ++i) {
        struct handoff_test test = {.context = open_context(adapters[i], NULL)};
        assert_int_equal(sulfur_embed_context_acquire_thread(test.context), SULFUR_STATUS_RESOURCE_BUSY);
        expect(test.context, sulfur_embed_register_bindings(test.context, &bind, 1));
        sulfur_embed_value busy = {0};
        expect(test.context, evaluate(test.context, "try_release()", true, &busy));
        assert_int_equal(busy.kind, SULFUR_EMBED_BOOL);
        assert_true(busy.as.boolean);
        sulfur_embed_value_release(&busy);
        expect(test.context, evaluate(test.context, i == 0 ? "shared = 40" : "globalThis.shared = 40", false, NULL));

        sulfur_event_context *events = NULL;
        assert_int_equal(sulfur_event_context_create(NULL, &events), SULFUR_STATUS_SUCCESS);
        static const sulfur_event_type event = {.size = sizeof(uint32_t)};
        sulfur_embed_registration registration;
        const sulfur_embed_callback callback = {.function = {.kind = SULFUR_EMBED_STRING,
            .as.string = {"try_release", 11}}};
        expect(test.context, sulfur_embed_event_on(test.context, events, &event, 0, &callback, NULL, &registration));
        assert_int_equal(sulfur_embed_context_release_thread(test.context), SULFUR_STATUS_RESOURCE_BUSY);
        expect(test.context, sulfur_embed_registration_remove(test.context, registration));
        sulfur_event_context_destroy(events);
        expect(test.context, sulfur_embed_context_release_thread(test.context));
        assert_false(sulfur_embed_context_is_owner(test.context));
        thrd_t worker;
        assert_int_equal(thrd_create(&worker, acquire_on_worker, &test), thrd_success);
        while (!atomic_load(&test.acquired)) thrd_yield();
        const sulfur_status contested = sulfur_embed_context_acquire_thread(test.context);
        atomic_store(&test.finish, true);
        assert_int_equal(thrd_join(worker, NULL), thrd_success);
        assert_int_equal(test.take, SULFUR_STATUS_SUCCESS);
        assert_int_equal(contested, SULFUR_STATUS_RESOURCE_BUSY);
        assert_int_equal(test.evaluate, SULFUR_STATUS_SUCCESS);
        assert_int_equal(test.value, 42);
        assert_int_equal(test.release, SULFUR_STATUS_SUCCESS);
        expect(test.context, sulfur_embed_context_acquire_thread(test.context));
        assert_int_equal(sulfur_embed_context_destroy(test.context), SULFUR_STATUS_SUCCESS);
    }
}

typedef struct deferred_load {
    sulfur_event_loop *loop;
    sulfur_event_timer timer;
    sulfur_sxi_scope *scope;
    sulfur_sxi_handle request;
    int64_t value;
} deferred_load;

static void finish_load(void *user)
{
    deferred_load *load = user;
    const sulfur_embed_value result = {.kind = SULFUR_EMBED_I64, .as.i64 = load->value};
    assert_int_equal(sulfur_sxi_complete(load->scope, load->request, SULFUR_SXI_FULFILLED, &result),
        SULFUR_STATUS_SUCCESS);
    load->timer = 0;
}

static sulfur_status begin_load(sulfur_sxi_scope *scope, sulfur_sxi_handle request,
    const sulfur_embed_value *argument, void *user)
{
    deferred_load *load = user;
    load->scope = scope;
    load->request = request;
    assert_int_equal(sulfur_embed_value_to_i64(argument, &load->value), SULFUR_STATUS_SUCCESS);
    return sulfur_event_loop_after(load->loop, 0, finish_load, load, &load->timer);
}

static void abort_load(sulfur_sxi_handle request, void *user)
{
    deferred_load *load = user;
    assert_int_equal(request, load->request);
    assert_int_equal(sulfur_event_loop_cancel_timer(load->loop, load->timer), SULFUR_STATUS_SUCCESS);
    load->timer = 0;
}

static bool allow_endpoint(const char *origin, const char *name, void *user)
{
    (void)user;
    return strcmp(origin, "local") == 0 && (strcmp(name, "slider") == 0 || strcmp(name, "load") == 0);
}

static void test_sxi_adapters(void **unused)
{
    (void)unused;
    const sulfur_embed_adapter *adapters[] = {sulfur_embed_javascript_adapter(), sulfur_embed_python_adapter()};
    const char *programs[] = {
        "let total = 0, resolve; const ready = new Promise(r => resolve = r);"
        "const [watch, task] = sxi([['subscribe','slider'], ['request','load',40]]);"
        "(async () => { const loaded = await ready; total += loaded; })();"
        "function sxi_receive(batch) {"
        " for (const {token,state,value} of batch) {"
        "   if (token === watch && state === 5) total += value;"
        "   if (token === task && state === 1) resolve(value);"
        "   sxi([['release',token]]);"
        " }}",
        "import asyncio\n"
        "loop = asyncio.SelectorEventLoop()\n"
        "ready = loop.create_future()\n"
        "total = 0\n"
        "watch, task = sxi([['subscribe','slider'], ['request','load',40]])\n"
        "def sxi_receive(batch):\n"
        "    global total\n"
        "    for item in batch:\n"
        "        token = item['token']\n"
        "        if token == watch and item['state'] == 5: total += item['value']\n"
        "        if token == task and item['state'] == 1:\n"
        "            ready.set_result(item['value'])\n"
        "            total += ready.result()\n"
        "            loop.close()\n"
        "        sxi([['release',token]])\n",
    };
    for (size_t i = 0; i < 2; ++i) {
        sulfur_embed_context *context = open_context(adapters[i], NULL);
        sulfur_runtime *runtime = NULL;
        deferred_load load = {0};
        const sulfur_runtime_configuration clock = {.mode = SULFUR_RUNTIME_MANUAL};
        expect(context, sulfur_runtime_create(&clock, &runtime));
        expect(context, sulfur_runtime_get_event_loop(runtime, &load.loop));
        const sulfur_sxi_endpoint endpoints[] = {{.name = "slider"}, {"load", begin_load, abort_load, &load}};
        const sulfur_sxi_configuration config = {.context = context, .origin = "local",
            .endpoints = endpoints, .endpoint_count = 2, .capacity = 4, .authorize = allow_endpoint};
        sulfur_sxi_scope *scope = NULL;
        expect(context, sulfur_sxi_scope_create(runtime, &config, &scope));
        if (i == 0) {
            sulfur_embed_registration jobs;
            expect(context, sulfur_embed_jobs_add(context, runtime, SULFUR_RUNTIME_END_TICK, -1, 4, &jobs));
        }
        expect(context, evaluate(context, programs[i], false, NULL));
        const sulfur_embed_value value = {.kind = SULFUR_EMBED_I64, .as.i64 = 2};
        expect(context, sulfur_sxi_publish(scope, 0, &value));
        expect(context, sulfur_runtime_initialize(runtime));
        expect(context, sulfur_runtime_tick(runtime));
        assert_true(load.timer != 0);
        sulfur_embed_value result = {0};
        expect(context, evaluate(context, "total", true, &result));
        assert_int_equal(result.as.i64, 2);
        sulfur_embed_value_release(&result);
        expect(context, sulfur_sxi_publish(scope, 0, &value));
        expect(context, sulfur_runtime_tick(runtime));
        assert_int_equal(load.timer, 0);
        expect(context, evaluate(context, "total", true, &result));
        assert_int_equal(result.as.i64, 42);
        sulfur_embed_value_release(&result);
        expect(context, evaluate(context, "sxi([['request','load',7]])", true, NULL));
        expect(context, sulfur_runtime_tick(runtime));
        assert_true(load.timer != 0);
        assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
        assert_int_equal(load.timer, 0);
        assert_int_equal(sulfur_runtime_tick(runtime), SULFUR_STATUS_SUCCESS);
        sulfur_runtime_destroy(runtime);
    }
}

static sulfur_event_flow publish_slider(const void *payload, void *user)
{
    const sulfur_embed_value *value = payload;
    const sulfur_embed_value vector = {.kind = SULFUR_EMBED_ARRAY, .as.array = {value, 1}};
    assert_int_equal(sulfur_sxi_publish(user, 0, &vector), SULFUR_STATUS_SUCCESS);
    return SULFUR_EVENT_CONTINUE;
}

static void test_sxi_lifetime(void **unused)
{
    (void)unused;
    sulfur_embed_context *context = open_context(sulfur_embed_javascript_adapter(), NULL);
    sulfur_runtime *runtime = NULL;
    const sulfur_runtime_configuration clock = {.mode = SULFUR_RUNTIME_MANUAL};
    expect(context, sulfur_runtime_create(&clock, &runtime));
    sulfur_event_context *events = NULL;
    expect(context, sulfur_runtime_get_events(runtime, &events));
    sulfur_embed_registration jobs;
    expect(context, sulfur_embed_jobs_add(context, runtime, SULFUR_RUNTIME_END_TICK, -1, 4, &jobs));
    const sulfur_sxi_endpoint endpoint = {.name = "slider"};
    sulfur_sxi_configuration config = {.context = context, .origin = "local", .endpoints = &endpoint,
        .endpoint_count = 1, .capacity = 3, .authorize = allow_endpoint};
    sulfur_sxi_scope *scope = NULL;
    expect(context, sulfur_sxi_scope_create(runtime, &config, &scope));
    expect(context, sulfur_embed_registration_remove(context, jobs));
    expect(context, evaluate(context, "const send = sxi; const [old] = send([['subscribe','slider']]);", false, NULL));
    expect(context, sulfur_sxi_scope_destroy(scope));
    assert_int_not_equal(evaluate(context, "send([['subscribe','slider']])", true, NULL), SULFUR_STATUS_SUCCESS);
    config.origin = "different";
    assert_int_equal(sulfur_sxi_scope_create(runtime, &config, &scope), SULFUR_STATUS_UNSUPPORTED);
    config.origin = "local";
    expect(context, sulfur_sxi_scope_create(runtime, &config, &scope));
    const char *program =
        "const [stale, invalid, current] = send([['release',old],['subscribe','slider\\0suffix'],['subscribe','slider']]);"
        "if (stale >= 0 || invalid >= 0 || current <= 0) throw Error('scope');"
        "let observed = 0; function sxi_receive(batch) {"
        " if (batch.length !== 1 || batch[0].token !== current) throw Error('subscription');"
        " observed = batch[0].value[0]; }";
    expect(context, evaluate(context, program, false, NULL));
    assert_int_not_equal(evaluate(context, "send([['subscribe','slider']])", true, NULL), SULFUR_STATUS_SUCCESS);
    const sulfur_event_type type = {.size = sizeof(sulfur_embed_value)};
    sulfur_event_subscription subscription;
    expect(context, sulfur_runtime_on(runtime, &type, 0, publish_slider, scope, &subscription));
    const sulfur_embed_value value = {.kind = SULFUR_EMBED_I64, .as.i64 = 71};
    expect(context, sulfur_event_enqueue(events, &type, &value));
    expect(context, sulfur_runtime_initialize(runtime));
    expect(context, sulfur_runtime_tick(runtime));
    sulfur_embed_value result = {0};
    expect(context, evaluate(context, "observed", true, &result));
    assert_int_equal(result.as.i64, 71);
    sulfur_embed_value_release(&result);
    expect(context, sulfur_event_off(events, subscription));
    expect(context, sulfur_sxi_scope_destroy(scope));
    assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
    sulfur_runtime_destroy(runtime);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_python), cmocka_unit_test(test_javascript), cmocka_unit_test(test_coexistence),
        cmocka_unit_test(test_value_budgets), cmocka_unit_test(test_sxi_adapters), cmocka_unit_test(test_sxi_lifetime),
        cmocka_unit_test(test_concurrency), cmocka_unit_test(test_execution_controls),
        cmocka_unit_test(test_artifacts_and_files), cmocka_unit_test(test_generic_load), cmocka_unit_test(test_thread_handoff),
    };
    int failures = cmocka_run_group_tests(tests, NULL, NULL);
    if (failures == 0 && Py_IsInitialized()) {
        if (sulfur_embed_python_finalize() != SULFUR_STATUS_SUCCESS) {
            return 1;
        }
    }
    return failures;
}
