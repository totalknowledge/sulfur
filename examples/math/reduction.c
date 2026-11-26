#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include <sulfur/math.h>

static const char *path_name(sulfur_math_execution_path path)
{
    if (path == SULFUR_MATH_EXECUTION_SCHEDULED) {
        return "scheduled";
    }
    if (path == SULFUR_MATH_EXECUTION_NATIVE) {
        return "native";
    }
    return "none";
}

int main(void)
{
    puts("Sulfur Math: Reduction\n======================");
    sulfur_math_context *ctx = NULL;
    if (sulfur_math_context_create(&ctx) != SULFUR_STATUS_SUCCESS) {
        return 1;
    }

    const uint64_t count = 8388608U;
    float *af = malloc((size_t)count * sizeof(*af));
    float *bf = malloc((size_t)count * sizeof(*bf));
    double *ad = malloc((size_t)count * sizeof(*ad));
    double *bd = malloc((size_t)count * sizeof(*bd));
    if (af == NULL || bf == NULL || ad == NULL || bd == NULL) {
        free(af); free(bf); free(ad); free(bd);
        sulfur_math_context_destroy(ctx);
        return 1;
    }
    double ref_sum = 0.0;
    double ref_comp = 0.0;
    double ref_dot = 0.0;
    double ref_dot_comp = 0.0;
    double ref_min = INFINITY;
    double ref_max = -INFINITY;
    for (uint64_t i = 0U; i < count; ++i) {
        const double x = (double)((i % 251U) + 1U) / 251.0;
        const double y = 1.0 + (double)(i % 13U) * 0.05;
        af[i] = (float)x;
        bf[i] = (float)y;
        ad[i] = x;
        bd[i] = y;
        const double ts = ref_sum + x;
        ref_comp += fabs(ref_sum) >= fabs(x) ? (ref_sum - ts) + x : (x - ts) + ref_sum;
        ref_sum = ts;
        const double p = x * y;
        const double td = ref_dot + p;
        ref_dot_comp += fabs(ref_dot) >= fabs(p) ? (ref_dot - td) + p : (p - td) + ref_dot;
        ref_dot = td;
        if (x < ref_min) { ref_min = x; }
        if (x > ref_max) { ref_max = x; }
    }
    ref_sum += ref_comp;
    ref_dot += ref_dot_comp;

    float sum_f32 = 0.0f;
    float dot_f32 = 0.0f;
    double sum_f64 = 0.0;
    double min_f64 = 0.0;
    double max_f64 = 0.0;
    double mean_f64 = 0.0;
    double dot_f64 = 0.0;
    sulfur_math_diagnostics diag = {0};

    bool ok = sulfur_reduce_sum_f32(ctx, af, count, &sum_f32) == SULFUR_STATUS_SUCCESS;
    (void)sulfur_math_last_diagnostics(ctx, &diag);
    printf("FP32 sum (%" PRIu64 " elems): %.3f (abs err %.3e), path=%s, elapsed=%.6f s, "
           "rate=%.2f Melem/s, partitions=%" PRIu64 ", devices=%zu\n",
           count, (double)sum_f32, fabs((double)sum_f32 - ref_sum), path_name(diag.path),
           diag.elapsed_seconds,
           diag.elapsed_seconds > 0.0 ? (double)count / diag.elapsed_seconds / 1.0e6 : 0.0,
           diag.partitions, diag.participating_devices);

    ok &= sulfur_reduce_sum_f64(ctx, ad, count, &sum_f64) == SULFUR_STATUS_SUCCESS;
    (void)sulfur_math_last_diagnostics(ctx, &diag);
    printf("FP64 sum (%" PRIu64 " elems): %.6f (abs err %.3e), path=%s, elapsed=%.6f s, "
           "rate=%.2f Melem/s, partitions=%" PRIu64 ", devices=%zu\n",
           count, sum_f64, fabs(sum_f64 - ref_sum), path_name(diag.path),
           diag.elapsed_seconds,
           diag.elapsed_seconds > 0.0 ? (double)count / diag.elapsed_seconds / 1.0e6 : 0.0,
           diag.partitions, diag.participating_devices);

    ok &= sulfur_reduce_min_f64(ctx, ad, count, &min_f64) == SULFUR_STATUS_SUCCESS &&
          sulfur_reduce_max_f64(ctx, ad, count, &max_f64) == SULFUR_STATUS_SUCCESS &&
          sulfur_reduce_mean_f64(ctx, ad, count, &mean_f64) == SULFUR_STATUS_SUCCESS &&
          sulfur_reduce_dot_f32(ctx, af, bf, count, &dot_f32) == SULFUR_STATUS_SUCCESS &&
          sulfur_reduce_dot_f64(ctx, ad, bd, count, &dot_f64) == SULFUR_STATUS_SUCCESS;
    (void)sulfur_math_last_diagnostics(ctx, &diag);
    printf("FP64 min=%.6f, max=%.6f, mean=%.6f\n", min_f64, max_f64, mean_f64);
    printf("FP64 dot=%.6f (abs err %.3e), path=%s, elapsed=%.6f s, partitions=%" PRIu64 "\n",
           dot_f64, fabs(dot_f64 - ref_dot), path_name(diag.path), diag.elapsed_seconds,
           diag.partitions);

    ok &= sulfur_math_approx_equal_f64((double)sum_f32, ref_sum, 1.0, 1.0e-5) &&
          sulfur_math_approx_equal_f64(sum_f64, ref_sum, 1.0e-6, 1.0e-11) &&
          sulfur_math_approx_equal_f64(min_f64, ref_min, 1.0e-12, 1.0e-12) &&
          sulfur_math_approx_equal_f64(max_f64, ref_max, 1.0e-12, 1.0e-12) &&
          sulfur_math_approx_equal_f64(mean_f64, ref_sum / (double)count, 1.0e-12, 1.0e-12) &&
          sulfur_math_approx_equal_f64((double)dot_f32, ref_dot, 1.0, 1.0e-5) &&
          sulfur_math_approx_equal_f64(dot_f64, ref_dot, 1.0e-6, 1.0e-11);

    puts(ok ? "Verification: Passed" : "Verification: Failed");
    free(af); free(bf); free(ad); free(bd);
    sulfur_math_context_destroy(ctx);
    return ok ? 0 : 1;
}
