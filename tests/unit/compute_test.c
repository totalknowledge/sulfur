#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>
#include <string.h>

#include <sulfur/compute.h>
#include "compute/compute_internal.h"

static const uint32_t sample_spirv[] = {
    0x07230203U, 0x00010000U, 0U, 10U, 0U,
    (5U << 16U) | 15U, 5U, 1U, 0x6E69616DU, 0U,
    (6U << 16U) | 16U, 1U, 17U, 4U, 1U, 1U,
};

static void test_program_validation(void **state)
{
    (void)state;
    sulfur_compute_program_desc desc = {
        .spirv = sample_spirv,
        .spirv_size = sizeof(sample_spirv),
        .entry_point = "main",
        .local_size = {4U, 1U, 1U},
    };
    sulfur_compute_program *program = NULL;
    assert_int_equal(sulfur_compute_program_create(&desc, &program), SULFUR_STATUS_SUCCESS);
    assert_non_null(program);
    program->pipelines = 1U;
    assert_int_equal(sulfur_compute_program_destroy(program), SULFUR_STATUS_RESOURCE_BUSY);
    program->pipelines = 0U;
    assert_int_equal(sulfur_compute_program_destroy(program), SULFUR_STATUS_SUCCESS);
    desc.entry_point = "other";
    assert_int_equal(sulfur_compute_program_create(&desc, &program), SULFUR_STATUS_INVALID_PROGRAM);
    desc.entry_point = "main";
    desc.local_size[0] = 8U;
    assert_int_equal(sulfur_compute_program_create(&desc, &program), SULFUR_STATUS_INVALID_PROGRAM);
    desc.local_size[0] = 4U;
    uint32_t invalid[sizeof(sample_spirv) / sizeof(uint32_t)];
    memcpy(invalid, sample_spirv, sizeof(invalid));
    invalid[0] = 0U;
    desc.spirv = invalid;
    assert_int_equal(sulfur_compute_program_create(&desc, &program), SULFUR_STATUS_INVALID_PROGRAM);
    desc.spirv = sample_spirv;
    desc.spirv_size -= 1U;
    assert_int_equal(sulfur_compute_program_create(&desc, &program), SULFUR_STATUS_INVALID_PROGRAM);
}

static void test_bindings_features_and_timing(void **state)
{
    (void)state;
    sulfur_compute_binding_desc bindings[2] = {
        {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_READ},
        {.binding = 0U, .kind = SULFUR_COMPUTE_STORAGE_BUFFER, .access = SULFUR_COMPUTE_WRITE},
    };
    sulfur_compute_program_desc desc = {
        .spirv = sample_spirv,
        .spirv_size = sizeof(sample_spirv),
        .entry_point = "main",
        .bindings = bindings,
        .binding_count = 2U,
        .local_size = {4U, 1U, 1U},
    };
    sulfur_compute_program *program = NULL;
    assert_int_equal(sulfur_compute_program_create(&desc, &program), SULFUR_STATUS_INVALID_PROGRAM);
    bindings[1].binding = 1U;
    bindings[1].kind = SULFUR_COMPUTE_UNIFORM_BUFFER;
    assert_int_equal(sulfur_compute_program_create(&desc, &program), SULFUR_STATUS_INVALID_PROGRAM);
    bindings[1].access = SULFUR_COMPUTE_READ;
    assert_int_equal(sulfur_compute_program_create(&desc, &program), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_compute_program_destroy(program), SULFUR_STATUS_SUCCESS);
    assert_false(sulfur_compute_features_supported(
        (sulfur_compute_capabilities){.float_64 = true},
        (sulfur_compute_capabilities){.float_32 = true}));
    assert_true(sulfur_compute_features_supported(
        (sulfur_compute_capabilities){.float_64 = true},
        (sulfur_compute_capabilities){.float_64 = true}));
    assert_float_equal(sulfur_compute_timestamp_seconds(14U, 2U, 4U, 1.0), 4.0e-9, 1.0e-12);
}

static void test_dispatch_validation(void **state)
{
    (void)state;
    sulfur_device_info info = {
        .limits = {
            .max_workgroup_count = {8U, 4U, 2U},
            .max_storage_buffer_range = 128U,
            .max_uniform_buffer_range = 64U,
            .min_storage_buffer_offset_alignment = 16U,
            .min_uniform_buffer_offset_alignment = 16U,
        },
    };
    sulfur_device device = {.info = &info};
    sulfur_compute_binding_desc expected = {
        .binding = 0U,
        .kind = SULFUR_COMPUTE_STORAGE_BUFFER,
        .access = SULFUR_COMPUTE_READ,
    };
    sulfur_compute_program program = {
        .bindings = &expected,
        .binding_count = 1U,
        .push_constant_size = 4U,
    };
    sulfur_compute_pipeline pipeline = {.program = &program, .device = &device};
    sulfur_buffer buffer = {.device = &device, .size = 128U, .usage = SULFUR_BUFFER_STORAGE};
    sulfur_compute_buffer_binding binding = {
        .binding = 0U, .buffer = &buffer, .offset = 16U, .size = 32U,
    };
    uint32_t parameter = 1U;
    sulfur_compute_dispatch dispatch = {
        .bindings = &binding,
        .binding_count = 1U,
        .push_constants = &parameter,
        .push_constant_size = 4U,
        .workgroups = {8U, 4U, 2U},
    };
    assert_int_equal(sulfur_compute_validate_dispatch(&pipeline, &dispatch), SULFUR_STATUS_SUCCESS);
    dispatch.workgroups[2] = 3U;
    assert_int_equal(sulfur_compute_validate_dispatch(&pipeline, &dispatch), SULFUR_STATUS_INVALID_RANGE);
    dispatch.workgroups[2] = 1U;
    binding.offset = 17U;
    assert_int_equal(sulfur_compute_validate_dispatch(&pipeline, &dispatch), SULFUR_STATUS_UNSUPPORTED);
    binding.offset = 112U;
    binding.size = 32U;
    assert_int_equal(sulfur_compute_validate_dispatch(&pipeline, &dispatch), SULFUR_STATUS_INVALID_RANGE);
    binding.offset = 16U;
    binding.size = 32U;
    buffer.usage = SULFUR_BUFFER_UNIFORM;
    assert_int_equal(sulfur_compute_validate_dispatch(&pipeline, &dispatch), SULFUR_STATUS_UNSUPPORTED);
    buffer.usage = SULFUR_BUFFER_STORAGE;
    sulfur_device other = {0};
    buffer.device = &other;
    assert_int_equal(sulfur_compute_validate_dispatch(&pipeline, &dispatch), SULFUR_STATUS_INVALID_ARGUMENT);
    buffer.device = &device;
    dispatch.push_constant_size = 0U;
    assert_int_equal(sulfur_compute_validate_dispatch(&pipeline, &dispatch), SULFUR_STATUS_INVALID_ARGUMENT);

    /* Batch validation edge cases (without requiring a Vulkan device) */
    sulfur_compute_execution *exec = NULL;
    assert_int_equal(sulfur_compute_submit_batch(NULL, &exec), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_compute_batch empty_batch = {.stages = NULL, .stage_count = 0U};
    assert_int_equal(sulfur_compute_submit_batch(&empty_batch, &exec), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_compute_stage bad_dep_stage = {
        .pipeline = &pipeline,
        .dispatch = dispatch,
        .dependencies = 0x80000000U,
    };
    sulfur_compute_batch bad_dep_batch = {.stages = &bad_dep_stage, .stage_count = 1U};
    assert_int_equal(sulfur_compute_submit_batch(&bad_dep_batch, &exec),
                     SULFUR_STATUS_INVALID_ARGUMENT);

    /* Cross-device stage mismatch must be rejected */
    dispatch.push_constant_size = 4U;
    sulfur_device other_dev = {.info = &info};
    sulfur_compute_pipeline other_pipe = {.program = &program, .device = &other_dev};
    sulfur_buffer other_buf = {.device = &other_dev, .size = 128U, .usage = SULFUR_BUFFER_STORAGE};
    sulfur_compute_buffer_binding other_binding = {
        .binding = 0U, .buffer = &other_buf, .offset = 16U, .size = 32U,
    };
    sulfur_compute_dispatch other_dispatch = dispatch;
    other_dispatch.bindings = &other_binding;
    sulfur_compute_stage cross_stages[2] = {
        {.pipeline = &pipeline, .dispatch = dispatch, .dependencies = SULFUR_COMPUTE_DEPENDENCY_NONE},
        {.pipeline = &other_pipe, .dispatch = other_dispatch,
         .dependencies = SULFUR_COMPUTE_DEPENDENCY_READ_AFTER_WRITE},
    };
    sulfur_compute_batch cross_batch = {.stages = cross_stages, .stage_count = 2U};
    assert_int_equal(sulfur_compute_submit_batch(&cross_batch, &exec),
                     SULFUR_STATUS_INVALID_ARGUMENT);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_program_validation),
        cmocka_unit_test(test_bindings_features_and_timing),
        cmocka_unit_test(test_dispatch_validation),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
