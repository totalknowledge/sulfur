#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/memory.h>
#include "memory/memory_internal.h"

static sulfur_device_information sample_device(void)
{
    sulfur_device_information info = {
        .memory_heap_count = 2U,
        .memory_type_count = 3U,
        .memory_heaps = {
            {.index = 0U, .size = 8192U, .available = true},
            {.index = 1U, .size = 8192U, .available = true, .device_local = true},
        },
        .memory_types = {
            {.index = 0U, .heap_index = 0U, .available = true,
             .host_visible = true, .host_coherent = true},
            {.index = 1U, .heap_index = 1U, .available = true, .device_local = true},
            {.index = 2U, .heap_index = 1U, .available = true, .device_local = true,
             .host_visible = true, .host_cached = true},
        },
    };
    return info;
}

static void test_memory_selection(void **state)
{
    (void)state;
    sulfur_device_information info = sample_device();
    sulfur_memory_properties none = {0};
    sulfur_memory_properties coherent = {.host_coherent = true};
    assert_int_equal(sulfur_select_memory_type(&info, 7U, 1024U,
                     SULFUR_MEMORY_DEVICE, none, none), 1U);
    assert_int_equal(sulfur_select_memory_type(&info, 7U, 1024U,
                     SULFUR_MEMORY_UPLOAD, none, none), 0U);
    assert_int_equal(sulfur_select_memory_type(&info, 7U, 1024U,
                     SULFUR_MEMORY_READBACK, none, none), 2U);
    assert_int_equal(sulfur_select_memory_type(&info, 7U, 1024U,
                     SULFUR_MEMORY_DEVICE, coherent, none), 0U);
    assert_int_equal(sulfur_select_memory_type(&info, 2U, 1024U,
                     SULFUR_MEMORY_HOST, none, none), UINT32_MAX);
    assert_int_equal(sulfur_select_memory_type(&info, 7U, 16384U,
                     SULFUR_MEMORY_DEVICE, none, none), UINT32_MAX);
    assert_int_equal(sulfur_select_memory_type(&info, 7U, 1024U,
                     SULFUR_MEMORY_DEVICE, (sulfur_memory_properties){.device_local = true,
                     .host_coherent = true}, none), UINT32_MAX);
    info.memory_heaps[1].budget_available = true;
    info.memory_heaps[1].budget = 1024U;
    info.memory_heaps[1].usage = 1024U;
    assert_int_equal(sulfur_select_memory_type(&info, 7U, 1024U,
                     SULFUR_MEMORY_DEVICE, none, none), 0U);
}

static void test_ranges_and_arguments(void **state)
{
    (void)state;
    assert_true(sulfur_buffer_range_valid(UINT64_MAX, UINT64_MAX - 3U, 3U));
    assert_false(sulfur_buffer_range_valid(UINT64_MAX, UINT64_MAX - 3U, 4U));
    assert_false(sulfur_buffer_range_valid(10U, 0U, 0U));
    assert_false(sulfur_buffer_range_valid(10U, 11U, 1U));
    assert_int_equal(sulfur_buffer_create(NULL, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_buffer_get_information(NULL, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_buffer_map(NULL, 0U, 1U, SULFUR_MAP_READ, NULL),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_buffer_unmap(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_buffer_write(NULL, 0U, NULL, 1U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_buffer_read(NULL, 0U, NULL, 1U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_buffer_copy(NULL, 0U, NULL, 0U, 1U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_device_memory_stats(NULL, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_noncoherent_alignment(void **state)
{
    (void)state;
    VkMappedMemoryRange range = sulfur_noncoherent_range(VK_NULL_HANDLE, 65U, 20U, 1024U, 64U);
    assert_int_equal(range.offset, 64U);
    assert_int_equal(range.size, 64U);
    range = sulfur_noncoherent_range(VK_NULL_HANDLE, 990U, 34U, 1024U, 64U);
    assert_int_equal(range.offset, 960U);
    assert_int_equal(range.size, VK_WHOLE_SIZE);
}

static void test_memory_accounting_snapshot(void **state)
{
    (void)state;
    sulfur_device_information info = sample_device();
    sulfur_device device = {
        .info = &info,
        .active_buffers = 2U,
        .active_allocations = 2U,
        .allocated_bytes = 256U,
        .peak_allocated_bytes = 512U,
        .uploaded_bytes = 64U,
        .downloaded_bytes = 32U,
    };
    sulfur_memory_stats stats;
    assert_int_equal(sulfur_device_memory_stats(&device, &stats), SULFUR_STATUS_SUCCESS);
    assert_int_equal(stats.active_buffers, 2U);
    assert_int_equal(stats.active_allocations, 2U);
    assert_int_equal(stats.allocated_bytes, 256U);
    assert_int_equal(stats.peak_allocated_bytes, 512U);
    assert_int_equal(stats.uploaded_bytes, 64U);
    assert_int_equal(stats.downloaded_bytes, 32U);
    assert_int_equal(stats.heap_count, 2U);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_memory_selection),
        cmocka_unit_test(test_ranges_and_arguments),
        cmocka_unit_test(test_noncoherent_alignment),
        cmocka_unit_test(test_memory_accounting_snapshot),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
