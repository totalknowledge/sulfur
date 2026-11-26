#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include <cmocka.h>

#include "benchmarks/benchmark.h"

static void test_registry_and_lookup(void **state)
{
    (void)state;
    assert_int_equal(bench_registry_count(), 7U);
    const char *expected[7] = {
        "matrix", "gravity", "intersection", "integration",
        "monte-carlo", "sorting", "convolution",
    };
    for (uint32_t i = 0U; i < 7U; ++i) {
        const bench_descriptor *d = bench_registry_get(i);
        assert_non_null(d);
        assert_string_equal(d->name, expected[i]);
        assert_ptr_equal(bench_registry_find(expected[i]), d);
    }
    assert_null(bench_registry_find("nonexistent"));
}

static void test_cli_parsing_and_validation(void **state)
{
    (void)state;
    bench_config cfg;
    char err[256] = {0};

    char *argv1[] = {
        "benchmark", "--size", "large", "--precision", "fp64",
        "--repeat", "7", "--warmup", "2", "--threads", "4", "--seed", "99",
        "--gpu", "0", "--backend", "native-single", "--backend", "sulfur-math",
        "--m", "64", "--k", "32", "--n", "48", "matrix", "sorting",
    };
    assert_true(bench_parse_args((int)(sizeof(argv1) / sizeof(argv1[0])), argv1,
                                 &cfg, err, sizeof(err)));
    assert_int_equal(cfg.size, BENCH_SIZE_LARGE);
    assert_int_equal(cfg.precision, BENCH_PREC_FP64);
    assert_int_equal(cfg.repeat, 7U);
    assert_int_equal(cfg.warmup, 2U);
    assert_int_equal(cfg.threads, 4U);
    assert_int_equal(cfg.seed, 99U);
    assert_int_equal(cfg.gpu_index, 0);
    assert_true(cfg.backend_enabled[BENCH_BACKEND_NATIVE_SINGLE]);
    assert_false(cfg.backend_enabled[BENCH_BACKEND_NATIVE_MULTI]);
    assert_false(cfg.backend_enabled[BENCH_BACKEND_RAW_VULKAN]);
    assert_false(cfg.backend_enabled[BENCH_BACKEND_SULFUR_COMPUTE]);
    assert_true(cfg.backend_enabled[BENCH_BACKEND_SULFUR_MATH]);
    assert_int_equal(cfg.mat_m, 64U);
    assert_int_equal(cfg.mat_k, 32U);
    assert_int_equal(cfg.mat_n, 48U);
    assert_int_equal(cfg.selected_count, 2U);
    assert_int_equal(cfg.sort_type, BENCH_SORT_F64);

    char *bad_size[] = {"benchmark", "--size", "gigantic"};
    assert_false(bench_parse_args(3, bad_size, &cfg, err, sizeof(err)));

    char *bad_bench[] = {"benchmark", "unknown-bench"};
    assert_false(bench_parse_args(2, bad_bench, &cfg, err, sizeof(err)));

    char *bad_repeat[] = {"benchmark", "--repeat", "0"};
    assert_false(bench_parse_args(3, bad_repeat, &cfg, err, sizeof(err)));

    char *bad_type[] = {"benchmark", "--type", "i16"};
    assert_false(bench_parse_args(3, bad_type, &cfg, err, sizeof(err)));
}

static void test_statistics_and_overflow_checks(void **state)
{
    (void)state;
    const bench_run_timing samples[5] = {
        {.total_s = 0.050, .upload_s = 0.005, .compute_host_s = 0.040, .readback_s = 0.005},
        {.total_s = 0.020, .upload_s = 0.002, .compute_host_s = 0.016, .readback_s = 0.002},
        {.total_s = 0.030, .upload_s = 0.003, .compute_host_s = 0.024, .readback_s = 0.003},
        {.total_s = 0.040, .upload_s = 0.004, .compute_host_s = 0.032, .readback_s = 0.004},
        {.total_s = 0.010, .upload_s = 0.001, .compute_host_s = 0.008, .readback_s = 0.001},
    };
    bench_stats st;
    bench_compute_stats(samples, 5U, 30.0, 60.0, &st);
    assert_true(fabs(st.first_s - 0.050) < 1.0e-12);
    assert_true(fabs(st.min_s - 0.010) < 1.0e-12);
    assert_true(fabs(st.max_s - 0.050) < 1.0e-12);
    assert_true(fabs(st.median_s - 0.030) < 1.0e-12);
    assert_true(fabs(st.mean_s - 0.030) < 1.0e-12);
    assert_true(fabs(st.primary_throughput - 1000.0) < 1.0e-6);
    assert_true(fabs(st.secondary_throughput - 2000.0) < 1.0e-6);

    uint64_t out = 0U;
    assert_false(bench_mul_u64(UINT64_MAX, 2U, &out));
    assert_true(bench_mul_u64(1024U, 1024U, &out));
    assert_int_equal(out, 1048576U);
}

static void test_unsupported_sorting_64bit_gpu_reporting(void **state)
{
    (void)state;
    bench_config cfg;
    bench_config_init(&cfg);
    cfg.sort_elements = 2048U;
    cfg.sort_type = BENCH_SORT_U64;
    cfg.sort_type_explicit = true;

    const bench_descriptor *d = bench_sorting_descriptor();
    void *ctx = NULL;
    bench_workload_info info = {0};
    char err[256] = {0};
    assert_true(d->prepare(&cfg, &ctx, &info, err, sizeof(err)));

    void *be = NULL;
    bench_init_info init = {0};
    char skip[256] = {0};
    assert_false(d->init_backend(ctx, BENCH_BACKEND_RAW_VULKAN, &be, &init, skip, sizeof(skip)));
    assert_true(strstr(skip, "u64") != NULL);
    assert_false(d->init_backend(ctx, BENCH_BACKEND_SULFUR_COMPUTE, &be, &init, skip, sizeof(skip)));
    assert_true(strstr(skip, "u64") != NULL);
    d->destroy(ctx);
}

static void test_all_seven_benchmarks_tiny_deterministic_and_json(void **state)
{
    (void)state;
    const char *json_file = "/tmp/sulfur_benchmark_unit_test.json";
    char *argv[] = {
        "benchmark",
        "--size", "small",
        "--repeat", "2",
        "--warmup", "1",
        "--threads", "2",
        "--seed", "1234",
        "--m", "32", "--k", "24", "--n", "28",
        "--bodies", "64", "--steps", "2",
        "--rays", "128", "--triangles", "32",
        "--intervals", "10000",
        "--trials", "256",
        "--elements", "2048", "--type", "u32", "--dist", "duplicates",
        "--width", "64", "--height", "48", "--radius", "3", "--passes", "1",
        "--json", (char *)json_file,
    };
    assert_int_equal(bench_run_cli((int)(sizeof(argv) / sizeof(argv[0])), argv), 0);

    FILE *fp = fopen(json_file, "r");
    assert_non_null(fp);
    char buf[512];
    const size_t n = fread(buf, 1U, sizeof(buf) - 1U, fp);
    fclose(fp);
    remove(json_file);
    buf[n] = '\0';
    assert_true(strstr(buf, "\"system\"") != NULL);
    assert_true(strstr(buf, "\"benchmarks\"") != NULL);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_registry_and_lookup),
        cmocka_unit_test(test_cli_parsing_and_validation),
        cmocka_unit_test(test_statistics_and_overflow_checks),
        cmocka_unit_test(test_unsupported_sorting_64bit_gpu_reporting),
        cmocka_unit_test(test_all_seven_benchmarks_tiny_deterministic_and_json),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
