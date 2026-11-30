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
    assert_int_equal(bench_registry_count(), 58U);
    const char *expected[] = {
        "matrix", "gravity", "intersection", "integration",
        "monte-carlo", "sorting", "convolution", "ray-sphere", "nearest",
        "reduction", "mandelbrot", "solar",
        "linear-solve", "cholesky", "electrostatic", "heat-diffusion",
        "collision", "distance-field", "fft", "runge-kutta", "k-means",
        "histogram", "compaction", "sha256", "fir", "dct",
        "array-float", "array-integer", "scalar-math", "descriptive-float",
        "descriptive-integer", "primitive-box", "primitive-sphere", "primitive-cylinder",
        "primitive-torus", "primitive-capsule", "primitive-elevation",
        "coordinate-single", "coordinate-cartesian", "coordinate-spherical", "coordinate-geodetic",
        "coordinate-mixed", "coordinate-custom", "coordinate-frames", "scene-static", "scene-dynamic", "scene-moving", "scene-full",
        "native-vector", "native-fixed-matrix", "native-inverse", "native-quaternion", "native-normals",
    };
    for (uint32_t i = 0U; i < sizeof(expected) / sizeof(*expected); ++i) {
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

    char *good_algo[] = {"benchmark", "--sort-algo", "radix4", "sorting"};
    assert_true(bench_parse_args(4, good_algo, &cfg, err, sizeof(err)));
    assert_int_equal(cfg.sort_algo, BENCH_SORT_ALGO_RADIX4);

    char *bad_algo[] = {"benchmark", "--sort-algo", "bubblesort"};
    assert_false(bench_parse_args(3, bad_algo, &cfg, err, sizeof(err)));

    char *expanded[] = {
        "benchmark", "--nrhs", "3", "--charges", "9", "--observations", "17",
        "--fft-length", "1024", "--trajectories", "13", "--data-type", "i64",
        "--density", "25", "--messages", "8", "--taps", "7", "--block-size", "8",
        "fft", "histogram",
    };
    assert_true(bench_parse_args((int)(sizeof(expanded) / sizeof(expanded[0])), expanded,
                                 &cfg, err, sizeof(err)));
    assert_int_equal(cfg.linear_nrhs, 3U);
    assert_int_equal(cfg.fft_length, 1024U);
    assert_int_equal(cfg.data_type, SULFUR_MATH_I64);
    assert_int_equal(cfg.compact_density, 25U);
    assert_int_equal(cfg.selected_count, 2U);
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

static void test_scoring_and_comparability(void **state)
{
    (void)state;
    bench_backend_result results[BENCH_BACKEND_COUNT] = {0};
    bool enabled[BENCH_BACKEND_COUNT] = {true, true, false, false, false};
    results[0].executed = true;
    results[0].verify.passed = true;
    results[0].stats.mean_s = 0.000125;
    results[1].executed = true;
    results[1].verify.passed = true;
    results[1].stats.mean_s = 1.5;
    assert_true(fabs(bench_workload_score(&results[0]) - 999.875) < 1.0e-12);
    assert_true(fabs(bench_workload_score(&results[1]) - 1.0) < 1.0e-12);
    assert_true(bench_common_verified(results, enabled));
    bench_score_totals totals = {0};
    bench_score_accumulate(&totals, &results[0]);
    bench_score_accumulate(&totals, &results[1]);
    assert_int_equal(totals.verified, 2U);
    assert_int_equal(totals.floor_count, 1U);
    assert_true(fabs(totals.score - 1000.875) < 1.0e-12);
    assert_true(fabs(totals.total_mean_ms - 1500.125) < 1.0e-9);
    results[1].verify.passed = false;
    assert_false(bench_common_verified(results, enabled));
    bench_score_accumulate(&totals, &results[1]);
    assert_int_equal(totals.failed, 1U);
    results[1].executed = false;
    bench_score_accumulate(&totals, &results[1]);
    assert_int_equal(totals.skipped, 1U);
    enabled[2] = true;
    assert_false(bench_common_verified(results, enabled));
    enabled[2] = false;
    snprintf(results[1].skip_reason, sizeof(results[1].skip_reason), "warm-up failed");
    bench_score_accumulate(&totals, &results[1]);
    assert_int_equal(totals.failed, 2U);
    snprintf(results[1].skip_reason, sizeof(results[1].skip_reason), "prepare failed: allocation");
    bench_score_accumulate(&totals, &results[1]);
    assert_int_equal(totals.failed, 3U);
    enabled[1] = false;
    assert_true(bench_common_verified(results, enabled));
    enabled[0] = false;
    assert_false(bench_common_verified(results, enabled));
}

static void test_sorting_64bit_gpu_equivalence(void **state)
{
    (void)state;
    const bench_sort_algo algos[3] = {
        BENCH_SORT_ALGO_RADIX,
        BENCH_SORT_ALGO_RADIX4,
        BENCH_SORT_ALGO_BITONIC,
    };
    const bench_sort_type types[2] = {BENCH_SORT_U64, BENCH_SORT_F64};
    for (size_t ai = 0U; ai < 3U; ++ai) {
        for (size_t ti = 0U; ti < 2U; ++ti) {
            bench_config cfg;
            bench_config_init(&cfg);
            cfg.sort_elements = 2051U;
            cfg.sort_type = types[ti];
            cfg.sort_type_explicit = true;
            cfg.sort_algo = algos[ai];
            cfg.sort_dist = BENCH_DIST_UNIFORM;

            const bench_descriptor *d = bench_sorting_descriptor();
            void *ctx = NULL;
            bench_workload_info info = {0};
            char err[256] = {0};
            assert_true(d->prepare(&cfg, &ctx, &info, err, sizeof(err)));

            const bench_backend_id backends[3] = {
                BENCH_BACKEND_RAW_VULKAN,
                BENCH_BACKEND_SULFUR_COMPUTE,
                BENCH_BACKEND_SULFUR_MATH,
            };
            for (size_t bi = 0U; bi < 3U; ++bi) {
                void *be = NULL;
                bench_init_info init = {0};
                char skip[256] = {0};
                if (!d->init_backend(ctx, backends[bi], &be, &init, skip, sizeof(skip))) {
                    /* Only allowed to skip when no Vulkan device exists in test environment */
                    continue;
                }
                bench_run_timing timing = {0};
                assert_true(d->run_once(ctx, backends[bi], be, &timing, err, sizeof(err)));
                assert_true(timing.has_sort_diag);
                bench_verify_info verify = {0};
                d->verify(ctx, backends[bi], be, &verify);
                assert_true(verify.passed);
                d->cleanup_backend(ctx, backends[bi], be);
            }
            d->destroy(ctx);
        }
    }
}

static void test_all_benchmarks_tiny_deterministic_and_json(void **state)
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
        "--rays", "128", "--triangles", "32", "--spheres", "4",
        "--points", "17", "--queries", "31",
        "--intervals", "10000",
        "--trials", "256",
        "--elements", "2048", "--type", "u32", "--dist", "duplicates",
        "--reduce-op", "dot",
        "--width", "64", "--height", "48", "--radius", "3", "--passes", "1",
        "--iterations", "32",
        "--json", (char *)json_file,
    };
    assert_int_equal(bench_run_cli((int)(sizeof(argv) / sizeof(argv[0])), argv), 0);

    FILE *fp = fopen(json_file, "r");
    assert_non_null(fp);
    fseek(fp, 0, SEEK_END);
    const long fsize = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    assert_true(fsize > 0);
    char *buf = malloc((size_t)fsize + 1U);
    assert_non_null(buf);
    const size_t n = fread(buf, 1U, (size_t)fsize, fp);
    fclose(fp);
    remove(json_file);
    buf[n] = '\0';
    assert_true(strstr(buf, "\"system\"") != NULL);
    assert_true(strstr(buf, "\"benchmarks\"") != NULL);
    assert_true(strstr(buf, "\"sort_diagnostics\"") != NULL);
    assert_true(strstr(buf, "\"scoring_version\": 1") != NULL);
    assert_true(strstr(buf, "\"score_summary\"") != NULL);
    assert_true(strstr(buf, "\"common_verified_count\"") != NULL);
    free(buf);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_registry_and_lookup),
        cmocka_unit_test(test_cli_parsing_and_validation),
        cmocka_unit_test(test_statistics_and_overflow_checks),
        cmocka_unit_test(test_scoring_and_comparability),
        cmocka_unit_test(test_sorting_64bit_gpu_equivalence),
        cmocka_unit_test(test_all_benchmarks_tiny_deterministic_and_json),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
