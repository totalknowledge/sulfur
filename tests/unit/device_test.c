#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/device.h>

#include "device/device_internal.h"

static void test_device_type_mapping(void **state)
{
    (void)state;
    assert_true(sulfur_device_type_from_vulkan(VK_PHYSICAL_DEVICE_TYPE_CPU) == SULFUR_DEVICE_TYPE_CPU);
    assert_true(sulfur_device_type_from_vulkan(VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) == SULFUR_DEVICE_TYPE_INTEGRATED_GPU);
    assert_true(sulfur_device_type_from_vulkan(VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) == SULFUR_DEVICE_TYPE_DISCRETE_GPU);
}

static void test_invalid_arguments(void **state)
{
    (void)state;
    assert_true(sulfur_device_init(NULL) == SULFUR_STATUS_INVALID_ARGUMENT);
    assert_true(sulfur_device_count(NULL, NULL) == SULFUR_STATUS_INVALID_ARGUMENT);
    assert_true(sulfur_device_get(NULL, 0U, NULL) == SULFUR_STATUS_INVALID_ARGUMENT);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_device_type_mapping),
        cmocka_unit_test(test_invalid_arguments),
    };

    return cmocka_run_group_tests(tests, NULL, NULL);
}
