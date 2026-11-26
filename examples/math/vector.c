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
    puts("Sulfur Math: Vector\n===================");
    const sulfur_vec3d a = sulfur_vec3d_make(3.0, 4.0, 0.0);
    const sulfur_vec3d b = sulfur_vec3d_make(0.0, 1.0, 0.0);
    const sulfur_vec3d sum = sulfur_vec3d_add(a, b);
    const sulfur_vec3d cross = sulfur_vec3d_cross(a, b);
    sulfur_vec3d unit = {0};
    sulfur_vec3d proj = {0};
    double angle = 0.0;
    if (sulfur_vec3d_normalize(a, &unit) != SULFUR_STATUS_SUCCESS ||
        sulfur_vec3d_project(a, b, &proj) != SULFUR_STATUS_SUCCESS ||
        sulfur_vec3d_angle(a, b, &angle) != SULFUR_STATUS_SUCCESS) {
        return 1;
    }
    printf("a + b = (%.3f, %.3f, %.3f)\n", sum.x, sum.y, sum.z);
    printf("a . b = %.3f\n", sulfur_vec3d_dot(a, b));
    printf("a x b = (%.3f, %.3f, %.3f)\n", cross.x, cross.y, cross.z);
    printf("|a| = %.3f, normalize(a) = (%.3f, %.3f, %.3f)\n",
           sulfur_vec3d_length(a), unit.x, unit.y, unit.z);
    printf("project(a onto b) = (%.3f, %.3f, %.3f)\n", proj.x, proj.y, proj.z);
    printf("angle(a, b) = %.6f rad (%.2f deg)\n", angle, sulfur_math_rad_to_deg_f64(angle));

    sulfur_math_context *ctx = NULL;
    if (sulfur_math_context_create(&ctx) != SULFUR_STATUS_SUCCESS) {
        return 1;
    }

    sulfur_vec3f small_in[8];
    sulfur_vec3f small_out[8];
    for (uint64_t i = 0U; i < 8U; ++i) {
        small_in[i] = sulfur_vec3f_make((float)(i + 1U), 2.0f, 3.0f);
    }
    sulfur_math_diagnostics diag = {0};
    if (sulfur_vec3f_array_normalize(ctx, small_in, small_out, 8U) != SULFUR_STATUS_SUCCESS) {
        sulfur_math_context_destroy(ctx);
        return 1;
    }
    (void)sulfur_math_last_diagnostics(ctx, &diag);
    printf("\nSmall vec3 normalize (8 vectors): path=%s, elapsed=%.6f s\n",
           path_name(diag.path), diag.elapsed_seconds);

    const uint64_t count = 1048576U;
    sulfur_vec3f *va = malloc((size_t)count * sizeof(*va));
    sulfur_vec3f *vb = malloc((size_t)count * sizeof(*vb));
    sulfur_vec3f *vo = malloc((size_t)count * sizeof(*vo));
    if (va == NULL || vb == NULL || vo == NULL) {
        free(va); free(vb); free(vo);
        sulfur_math_context_destroy(ctx);
        return 1;
    }
    for (uint64_t i = 0U; i < count; ++i) {
        va[i] = sulfur_vec3f_make((float)((i % 97U) + 1U), (float)((i % 53U) + 1U), 1.5f);
        vb[i] = sulfur_vec3f_make(0.5f, (float)((i % 29U) + 1U), -2.0f);
    }
    bool ok = true;
    for (uint32_t r = 0U; r < 2U; ++r) {
        if (sulfur_vec3f_array_cross(ctx, va, vb, vo, count) != SULFUR_STATUS_SUCCESS) {
            ok = false;
            break;
        }
        (void)sulfur_math_last_diagnostics(ctx, &diag);
        if (r == 1U) {
            printf("Large vec3 cross (%" PRIu64 " vectors): path=%s, elapsed=%.6f s, "
                   "rate=%.2f Mvec/s, devices=%zu\n",
                   count, path_name(diag.path), diag.elapsed_seconds,
                   diag.elapsed_seconds > 0.0 ? (double)count / diag.elapsed_seconds / 1.0e6 : 0.0,
                   diag.participating_devices);
        }
    }
    for (uint64_t i = 0U; ok && i < count; ++i) {
        const sulfur_vec3f ref = sulfur_vec3f_cross(va[i], vb[i]);
        ok &= sulfur_vec3f_approx_equal(vo[i], ref, 1.0e-4f, 1.0e-4f);
    }
    puts(ok ? "Verification: Passed" : "Verification: Failed");
    free(va); free(vb); free(vo);
    sulfur_math_context_destroy(ctx);
    return ok ? 0 : 1;
}
