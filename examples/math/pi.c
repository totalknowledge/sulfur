#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <sulfur/math.h>

#include "platform/platform_internal.h"

static double now_seconds(void)
{
    struct timespec ts;
    if (sulfur_monotonic_time(&ts) != 0) {
        return 0.0;
    }
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1.0e9;
}

static bool run_pi(sulfur_math_context *ctx, uint64_t samples, bool fp64)
{
    const uint64_t chunk_cap = 2097152U;
    const uint64_t buf_elems = samples < chunk_cap ? samples : chunk_cap;
    void *xs = malloc((size_t)buf_elems * (fp64 ? sizeof(double) : sizeof(float)));
    void *work = malloc((size_t)buf_elems * (fp64 ? sizeof(double) : sizeof(float)));
    if (xs == NULL || work == NULL) {
        free(xs);
        free(work);
        return false;
    }
    const double started = now_seconds();
    double total = 0.0;
    double comp = 0.0;
    size_t max_devices = 0U;
    sulfur_math_execution_path path = SULFUR_MATH_EXECUTION_NONE;
    bool ok = true;
    for (uint64_t base = 0U; ok && base < samples; base += buf_elems) {
        const uint64_t n = samples - base < buf_elems ? samples - base : buf_elems;
        if (fp64) {
            double *xd = xs;
            const double inv_n = 1.0 / (double)samples;
            for (uint64_t i = 0U; i < n; ++i) {
                xd[i] = ((double)(base + i) + 0.5) * inv_n;
            }
            double part = 0.0;
            ok = sulfur_array_mul_f64(ctx, xd, xd, work, n) == SULFUR_STATUS_SUCCESS &&
                 sulfur_array_add_scalar_f64(ctx, work, 1.0, work, n) == SULFUR_STATUS_SUCCESS &&
                 sulfur_array_scalar_div_f64(ctx, 4.0, work, work, n) == SULFUR_STATUS_SUCCESS &&
                 sulfur_reduce_sum_f64(ctx, work, n, &part) == SULFUR_STATUS_SUCCESS;
            if (ok) {
                const double t = total + part;
                comp += fabs(total) >= fabs(part) ? (total - t) + part : (part - t) + total;
                total = t;
            }
        } else {
            float *xf = xs;
            const float inv_n = 1.0f / (float)samples;
            for (uint64_t i = 0U; i < n; ++i) {
                xf[i] = ((float)(base + i) + 0.5f) * inv_n;
            }
            float part = 0.0f;
            ok = sulfur_array_mul_f32(ctx, xf, xf, work, n) == SULFUR_STATUS_SUCCESS &&
                 sulfur_array_add_scalar_f32(ctx, work, 1.0f, work, n) == SULFUR_STATUS_SUCCESS &&
                 sulfur_array_scalar_div_f32(ctx, 4.0f, work, work, n) == SULFUR_STATUS_SUCCESS &&
                 sulfur_reduce_sum_f32(ctx, work, n, &part) == SULFUR_STATUS_SUCCESS;
            if (ok) {
                const double p = (double)part;
                const double t = total + p;
                comp += fabs(total) >= fabs(p) ? (total - t) + p : (p - t) + total;
                total = t;
            }
        }
        sulfur_math_diagnostics diag = {0};
        if (ok && sulfur_math_last_diagnostics(ctx, &diag) == SULFUR_STATUS_SUCCESS) {
            if (diag.participating_devices > max_devices) {
                max_devices = diag.participating_devices;
            }
            if (diag.path != SULFUR_MATH_EXECUTION_NONE) {
                path = diag.path;
            }
        }
    }
    const double elapsed = now_seconds() - started;
    const double pi_est = (total + comp) / (double)samples;
    const double pi_ref = 3.14159265358979323846;
    const double abs_err = fabs(pi_est - pi_ref);
    const double midpoint_theory = 1.0 / (12.0 * (double)samples * (double)samples);
    printf("\nPrecision: FP%u\n"
           "Samples: %" PRIu64 "\n"
           "Calculated pi: %.15f\n"
           "Reference  pi: %.15f\n"
           "Absolute error: %.3e (theoretical midpoint error ~ %.3e)\n"
           "Elapsed: %.6f s (%.2f Msamples/s)\n"
           "Execution path: %s, participating devices: %zu\n",
           fp64 ? 64U : 32U, samples, pi_est, pi_ref, abs_err, midpoint_theory,
           elapsed, elapsed > 0.0 ? (double)samples / elapsed / 1.0e6 : 0.0,
           path == SULFUR_MATH_EXECUTION_SCHEDULED ? "scheduled" : "native", max_devices);
    const double tol = fp64 ? 1.0e-11 + 10.0 * midpoint_theory : 5.0e-6 + 10.0 * midpoint_theory;
    ok &= abs_err <= tol;
    free(xs);
    free(work);
    return ok;
}

int main(int argc, char **argv)
{
    uint64_t samples = 4194304U;
    for (int i = 1; i + 1 < argc; i += 2) {
        if (strcmp(argv[i], "--samples") == 0) {
            errno = 0;
            char *end = NULL;
            unsigned long long parsed = strtoull(argv[i + 1], &end, 10);
            if (errno != 0 || end == argv[i + 1] || *end != '\0' || parsed == 0U) {
                fprintf(stderr, "Invalid sample count: %s\n", argv[i + 1]);
                return 1;
            }
            samples = parsed;
        } else {
            fprintf(stderr, "Unknown option: %s\n", argv[i]);
            return 1;
        }
    }
    puts("Sulfur Math: Pi via Composite Midpoint Integration\n"
         "==================================================");
    sulfur_math_context *ctx = NULL;
    if (sulfur_math_context_create(&ctx) != SULFUR_STATUS_SUCCESS) {
        return 1;
    }
    const bool ok32 = run_pi(ctx, samples, false);
    const bool ok64 = run_pi(ctx, samples, true);
    sulfur_math_context_destroy(ctx);
    const bool ok = ok32 && ok64;
    puts(ok ? "\nVerification: Passed" : "\nVerification: Failed");
    return ok ? 0 : 1;
}
