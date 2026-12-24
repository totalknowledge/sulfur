#define _GNU_SOURCE

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/embed/webassembly.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

enum {PAGE_BYTES = 65536, NO_MAXIMUM = 0};

typedef struct memory_module {
    unsigned char bytes[64];
    size_t size;
} memory_module;

static void append(memory_module *module, const void *bytes, size_t size)
{
    assert_true(size <= sizeof(module->bytes) - module->size);
    memcpy(module->bytes + module->size, bytes, size);
    module->size += size;
}

// Exports run(i32) -> i32, which returns memory.grow of its argument or the argument itself.
static memory_module make_module(unsigned char minimum, unsigned char maximum, bool grows)
{
    static const unsigned char header[] = {0, 'a', 's', 'm', 1, 0, 0, 0,
        1, 6, 1, 0x60, 1, 0x7f, 1, 0x7f, 3, 2, 1, 0};
    static const unsigned char export[] = {7, 7, 1, 3, 'r', 'u', 'n', 0, 0};
    static const unsigned char grow[] = {10, 8, 1, 6, 0, 0x20, 0, 0x40, 0, 0x0b};
    static const unsigned char identity[] = {10, 6, 1, 4, 0, 0x20, 0, 0x0b};
    const unsigned char unbounded[] = {5, 3, 1, 0, minimum};
    const unsigned char bounded[] = {5, 4, 1, 1, minimum, maximum};
    memory_module module = {0};
    append(&module, header, sizeof(header));
    if (maximum == NO_MAXIMUM) append(&module, unbounded, sizeof(unbounded));
    else append(&module, bounded, sizeof(bounded));
    append(&module, export, sizeof(export));
    if (grows) append(&module, grow, sizeof(grow));
    else append(&module, identity, sizeof(identity));
    return module;
}

static sulfur_embed_context *create_context(uint32_t memory_pages)
{
    const sulfur_embed_webassembly_configuration wasm = {.memory_pages = memory_pages};
    const sulfur_embed_configuration config = {.adapter_config = &wasm, .memory_limit_bytes = 64U << 20};
    sulfur_embed_context *context = NULL;
    assert_int_equal(sulfur_embed_context_create(sulfur_embed_webassembly_adapter(), &config, &context, NULL),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_embed_context_initialize(context), SULFUR_STATUS_SUCCESS);
    return context;
}

// WAMR logs to stdout, so everything written there while loading is captured.
static sulfur_status load_module(sulfur_embed_context *context, const memory_module *module, char *output, size_t capacity)
{
    const sulfur_embed_request request = {.operation = SULFUR_EMBED_LOAD_ARTIFACT,
        .as.artifact = {module->bytes, module->size}};
    FILE *capture = tmpfile();
    assert_non_null(capture);
    assert_int_equal(fflush(stdout), 0);
    const int saved = dup(STDOUT_FILENO);
    assert_true(saved >= 0);
    assert_true(dup2(fileno(capture), STDOUT_FILENO) >= 0);
    const sulfur_status status = sulfur_embed_execute(context, &request, NULL);
    const int flushed = fflush(stdout);
    const int restored = dup2(saved, STDOUT_FILENO);
    close(saved);
    assert_int_equal(flushed, 0);
    assert_true(restored >= 0);
    rewind(capture);
    output[fread(output, 1, capacity - 1, capture)] = '\0';
    assert_int_equal(fclose(capture), 0);
    return status;
}

static void load_quietly(sulfur_embed_context *context, const memory_module *module)
{
    char output[512];
    assert_int_equal(load_module(context, module, output, sizeof(output)), SULFUR_STATUS_SUCCESS);
    assert_string_equal(output, "");
}

static int64_t run(sulfur_embed_context *context, int64_t number)
{
    const sulfur_embed_value argument = {.kind = SULFUR_EMBED_I64, .as.i64 = number};
    const sulfur_embed_request call = {.operation = SULFUR_EMBED_CALL, .as.call = {.name = "run",
        .arguments = &argument, .count = 1}};
    sulfur_embed_value result = {0};
    assert_int_equal(sulfur_embed_execute(context, &call, &result), SULFUR_STATUS_SUCCESS);
    assert_int_equal(result.kind, SULFUR_EMBED_I64);
    const int64_t returned = result.as.i64;
    sulfur_embed_value_release(&result);
    return returned;
}

static void test_fixed_memory_loads_quietly(void **unused)
{
    (void)unused;
    const unsigned char maximums[] = {NO_MAXIMUM, 2, 100};
    for (size_t i = 0; i < sizeof(maximums); ++i) {
        const memory_module module = make_module(2, maximums[i], false);
        // A limit of two pages equals the initial memory; 512 pages is well above it.
        const uint32_t limits[] = {2, 512};
        for (size_t j = 0; j < sizeof(limits) / sizeof(*limits); ++j) {
            sulfur_embed_context *context = create_context(limits[j]);
            load_quietly(context, &module);
            assert_int_equal(run(context, 7), 7);
            char byte = 1;
            assert_int_equal(sulfur_embed_webassembly_read_memory(context, 2 * PAGE_BYTES - 1, &byte, 1),
                SULFUR_STATUS_SUCCESS);
            assert_int_equal(byte, 0);
            assert_int_equal(sulfur_embed_webassembly_read_memory(context, 2 * PAGE_BYTES, &byte, 1),
                SULFUR_STATUS_INVALID_RANGE);
            assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
        }
    }
}

static void test_growth_stops_at_limit(void **unused)
{
    (void)unused;
    const unsigned char maximums[] = {NO_MAXIMUM, 4, 100};
    for (size_t i = 0; i < sizeof(maximums); ++i) {
        const memory_module module = make_module(2, maximums[i], true);
        sulfur_embed_context *context = create_context(4);
        load_quietly(context, &module);
        assert_int_equal(run(context, 3), -1);
        assert_int_equal(run(context, 2), 2);
        assert_int_equal(run(context, 1), -1);
        assert_int_equal(run(context, 0), 4);
        assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
    }
}

static void test_growth_stops_at_module_maximum(void **unused)
{
    (void)unused;
    const memory_module module = make_module(2, 3, true);
    sulfur_embed_context *context = create_context(512);
    load_quietly(context, &module);
    assert_int_equal(run(context, 1), 2);
    assert_int_equal(run(context, 1), -1);
    assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
}

static void test_initial_memory_above_limit_is_rejected(void **unused)
{
    (void)unused;
    for (unsigned grows = 0; grows < 2; ++grows) {
        const memory_module module = make_module(3, NO_MAXIMUM, grows != 0);
        sulfur_embed_context *context = create_context(2);
        char output[512];
        assert_int_equal(load_module(context, &module, output, sizeof(output)), SULFUR_STATUS_INVALID_PROGRAM);
        assert_int_equal(sulfur_embed_context_destroy(context), SULFUR_STATUS_SUCCESS);
    }
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_fixed_memory_loads_quietly),
        cmocka_unit_test(test_growth_stops_at_limit),
        cmocka_unit_test(test_growth_stops_at_module_maximum),
        cmocka_unit_test(test_initial_memory_above_limit_is_rejected),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
