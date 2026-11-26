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
    puts("Sulfur Math: Arithmetic\n=======================");
    const double rad = sulfur_math_deg_to_rad_f64(270.0);
    printf("Scalar clamp(12.5, 0, 10) = %.2f\n", sulfur_math_clamp_f64(12.5, 0.0, 10.0));
    printf("Scalar lerp(2, 10, 0.25) = %.2f\n", sulfur_math_lerp_f64(2.0, 10.0, 0.25));
    printf("Angle wrap(270 deg) = %.6f rad (%.2f deg)\n",
           sulfur_math_wrap_angle_f64(rad),
           sulfur_math_rad_to_deg_f64(sulfur_math_wrap_angle_f64(rad)));

    sulfur_math_context *ctx = NULL;
    if (sulfur_math_context_create(&ctx) != SULFUR_STATUS_SUCCESS) {
        return 1;
    }

    float small_a[16];
    float small_b[16];
    float small_out[16];
    for (uint64_t i = 0U; i < 16U; ++i) {
        small_a[i] = (float)i * 1.5f;
        small_b[i] = 2.0f + (float)i * 0.25f;
    }
    if (sulfur_array_add_f32(ctx, small_a, small_b, small_out, 16U) != SULFUR_STATUS_SUCCESS) {
        sulfur_math_context_destroy(ctx);
        return 1;
    }
    sulfur_math_diagnostics diag = {0};
    (void)sulfur_math_last_diagnostics(ctx, &diag);
    printf("\nSmall FP32 array add (16 elements): path=%s, elapsed=%.6f s, out[15]=%.2f\n",
           path_name(diag.path), diag.elapsed_seconds, small_out[15]);

    const uint64_t count = 4194304U;
    float *af = malloc((size_t)count * sizeof(*af));
    float *bf = malloc((size_t)count * sizeof(*bf));
    float *of = malloc((size_t)count * sizeof(*of));
    double *ad = malloc((size_t)count * sizeof(*ad));
    double *bd = malloc((size_t)count * sizeof(*bd));
    double *od = malloc((size_t)count * sizeof(*od));
    if (af == NULL || bf == NULL || of == NULL || ad == NULL || bd == NULL || od == NULL) {
        free(af); free(bf); free(of); free(ad); free(bd); free(od);
        sulfur_math_context_destroy(ctx);
        return 1;
    }
    for (uint64_t i = 0U; i < count; ++i) {
        const double x = (double)(i % 1024U) * 0.25 + 1.0;
        const double y = (double)((i * 7U) % 512U) * 0.125 + 0.5;
        af[i] = (float)x;
        bf[i] = (float)y;
        ad[i] = x;
        bd[i] = y;
    }

    bool ok = true;
    for (uint32_t r = 0U; r < 2U; ++r) {
        if (sulfur_array_add_f32(ctx, af, bf, of, count) != SULFUR_STATUS_SUCCESS) {
            ok = false;
            break;
        }
        (void)sulfur_math_last_diagnostics(ctx, &diag);
        if (r == 1U) {
            printf("Large FP32 array add (%" PRIu64 " elements): path=%s, init=%.6f s, elapsed=%.6f s, "
                   "rate=%.2f Melem/s, devices=%zu\n",
                   count, path_name(diag.path), diag.initialization_seconds, diag.elapsed_seconds,
                   diag.elapsed_seconds > 0.0 ? (double)count / diag.elapsed_seconds / 1.0e6 : 0.0,
                   diag.participating_devices);
        }
    }
    for (uint64_t i = 0U; ok && i < count; ++i) {
        ok &= sulfur_math_approx_equal_f32(of[i], af[i] + bf[i], 1.0e-5f, 1.0e-5f);
    }

    for (uint32_t r = 0U; ok && r < 2U; ++r) {
        if (sulfur_array_lerp_f64(ctx, ad, bd, 0.35, od, count) != SULFUR_STATUS_SUCCESS) {
            ok = false;
            break;
        }
        (void)sulfur_math_last_diagnostics(ctx, &diag);
        if (r == 1U) {
            printf("Large FP64 array lerp (%" PRIu64 " elements): path=%s, init=%.6f s, elapsed=%.6f s, "
                   "rate=%.2f Melem/s, devices=%zu\n",
                   count, path_name(diag.path), diag.initialization_seconds, diag.elapsed_seconds,
                   diag.elapsed_seconds > 0.0 ? (double)count / diag.elapsed_seconds / 1.0e6 : 0.0,
                   diag.participating_devices);
        }
    }
    for (uint64_t i = 0U; ok && i < count; ++i) {
        ok &= sulfur_math_approx_equal_f64(od[i], ad[i] + (bd[i] - ad[i]) * 0.35, 1.0e-12, 1.0e-12);
    }

    puts(ok ? "Verification: Passed" : "Verification: Failed");
    free(af); free(bf); free(of); free(ad); free(bd); free(od);
    sulfur_math_context_destroy(ctx);
    return ok ? 0 : 1;
}
