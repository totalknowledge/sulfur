#include <stdio.h>

#include <sulfur/device.h>

int main(void)
{
    sulfur_device_context *context = NULL;
    sulfur_status status = sulfur_device_init(&context);

    if (status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
        status == SULFUR_STATUS_NO_PHYSICAL_DEVICES) {
        puts("SKIP: No suitable Vulkan implementation or physical device is available");
        return 0;
    }

    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "FAIL: %s\n", sulfur_status_string(status));
        return 1;
    }

    size_t count = 0U;
    status = sulfur_device_count(context, &count);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "FAIL: device count failed: %s\n", sulfur_status_string(status));
        sulfur_device_destroy(context);
        return 1;
    }

    for (size_t i = 0U; i < count; ++i) {
        sulfur_device_info info;
        status = sulfur_device_get(context, i, &info);
        if (status != SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "FAIL: device retrieval failed: %s\n", sulfur_status_string(status));
            sulfur_device_destroy(context);
            return 1;
        }
        /* Extension availability vs supported capability consistency */
        if (info.capabilities.cooperative_matrix &&
            (!info.specialized.has_coop_matrix_ext || info.specialized.coop_matrix_mode_count == 0U)) {
            fprintf(stderr, "FAIL: device %zu reports cooperative_matrix without ext/modes\n", i);
            sulfur_device_destroy(context);
            return 1;
        }
        if (info.capabilities.ray_query &&
            (!info.specialized.has_ray_query_ext || !info.specialized.has_acceleration_structure_ext ||
             !info.specialized.has_buffer_device_address_ext)) {
            fprintf(stderr, "FAIL: device %zu reports ray_query without required extensions\n", i);
            sulfur_device_destroy(context);
            return 1;
        }
        /* Verify opening with default features does NOT silently report unrequested specialized features enabled */
        sulfur_device *plain = NULL;
        if (sulfur_device_open(context, i, NULL, &plain) == SULFUR_STATUS_SUCCESS) {
            sulfur_compute_capabilities enabled = {0};
            if (sulfur_device_enabled_features(plain, &enabled) != SULFUR_STATUS_SUCCESS ||
                enabled.cooperative_matrix || enabled.ray_query || enabled.integer_dot_product) {
                fprintf(stderr, "FAIL: unrequested specialized features reported enabled on device %zu\n", i);
                (void)sulfur_device_close(plain);
                sulfur_device_destroy(context);
                return 1;
            }
            (void)sulfur_device_close(plain);
        }
        /* Verify opening with core + subgroup features succeeds and reports them enabled */
        sulfur_compute_capabilities core_req = {
            .float_64 = info.capabilities.float_64,
            .subgroup_arithmetic = info.capabilities.subgroup_arithmetic,
            .subgroup_ballot = info.capabilities.subgroup_ballot,
            .subgroup_vote = info.capabilities.subgroup_vote,
            .subgroup_shuffle = info.capabilities.subgroup_shuffle,
            .subgroup_compute = info.capabilities.subgroup_compute,
        };
        sulfur_device *core_dev = NULL;
        if (sulfur_device_open(context, i, &core_req, &core_dev) != SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "FAIL: opening device %zu with core+subgroup features failed\n", i);
            sulfur_device_destroy(context);
            return 1;
        }
        sulfur_compute_capabilities enabled = {0};
        if (sulfur_device_enabled_features(core_dev, &enabled) != SULFUR_STATUS_SUCCESS ||
            enabled.subgroup_arithmetic != core_req.subgroup_arithmetic ||
            enabled.subgroup_compute != core_req.subgroup_compute ||
            enabled.cooperative_matrix || enabled.ray_query || enabled.integer_dot_product) {
            fprintf(stderr, "FAIL: enabled core/subgroup feature mismatch on device %zu\n", i);
            (void)sulfur_device_close(core_dev);
            sulfur_device_destroy(context);
            return 1;
        }
        (void)sulfur_device_close(core_dev);

        /* Verify opening with specialized features (may be unavailable under ASan virtual-memory reservation) */
        sulfur_compute_capabilities req = core_req;
        req.cooperative_matrix = info.capabilities.cooperative_matrix;
        req.ray_query = info.capabilities.ray_query;
        req.integer_dot_product = info.capabilities.integer_dot_product;
        sulfur_device *spec = NULL;
        const sulfur_status spec_status = sulfur_device_open(context, i, &req, &spec);
        if (spec_status == SULFUR_STATUS_SUCCESS) {
            enabled = (sulfur_compute_capabilities){0};
            if (sulfur_device_enabled_features(spec, &enabled) != SULFUR_STATUS_SUCCESS ||
                enabled.cooperative_matrix != req.cooperative_matrix ||
                enabled.ray_query != req.ray_query ||
                enabled.integer_dot_product != req.integer_dot_product) {
                fprintf(stderr, "FAIL: enabled specialized feature mismatch on device %zu\n", i);
                (void)sulfur_device_close(spec);
                sulfur_device_destroy(context);
                return 1;
            }
            (void)sulfur_device_close(spec);
        } else if (spec_status != SULFUR_STATUS_INITIALIZATION_FAILED &&
                   spec_status != SULFUR_STATUS_ALLOCATION_FAILED) {
            fprintf(stderr, "FAIL: unexpected status opening specialized features on device %zu: %s\n",
                    i, sulfur_status_string(spec_status));
            sulfur_device_destroy(context);
            return 1;
        }
    }

    if (sulfur_device_get(context, count, &(sulfur_device_info){0}) != SULFUR_STATUS_INVALID_DEVICE_INDEX) {
        fprintf(stderr, "FAIL: invalid device index was not rejected\n");
        sulfur_device_destroy(context);
        return 1;
    }

    sulfur_device_destroy(context);

    context = NULL;
    status = sulfur_device_init(&context);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_device_destroy(context);
    }

    puts("PASS: Vulkan device discovery integration test");
    return 0;
}
