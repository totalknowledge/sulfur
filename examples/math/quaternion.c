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
    puts("Sulfur Math: Quaternion\n=======================");
    sulfur_quatd qz = {0};
    sulfur_quatd qx = {0};
    sulfur_vec3d rotated = {0};
    sulfur_quatd mid = {0};
    if (sulfur_quatd_from_axis_angle(sulfur_vec3d_make(0.0, 0.0, 1.0),
                                     SULFUR_MATH_PI_F64 * 0.5, &qz) != SULFUR_STATUS_SUCCESS ||
        sulfur_quatd_from_axis_angle(sulfur_vec3d_make(1.0, 0.0, 0.0),
                                     SULFUR_MATH_PI_F64 * 0.5, &qx) != SULFUR_STATUS_SUCCESS) {
        return 1;
    }
    const sulfur_quatd composed = sulfur_quatd_multiply(qx, qz);
    if (sulfur_quatd_rotate_vec3(composed, sulfur_vec3d_make(1.0, 0.0, 0.0), &rotated) !=
        SULFUR_STATUS_SUCCESS ||
        sulfur_quatd_slerp(sulfur_quatd_identity(), qz, 0.5, &mid) != SULFUR_STATUS_SUCCESS) {
        return 1;
    }
    sulfur_vec3d mid_rot = {0};
    if (sulfur_quatd_rotate_vec3(mid, sulfur_vec3d_make(1.0, 0.0, 0.0), &mid_rot) !=
        SULFUR_STATUS_SUCCESS) {
        return 1;
    }
    printf("Rotate (1,0,0) by R_x(90)*R_z(90) = (%.6f, %.6f, %.6f)\n",
           rotated.x, rotated.y, rotated.z);
    printf("Slerp(I, R_z(90), 0.5) applied to (1,0,0) = (%.6f, %.6f, %.6f)\n",
           mid_rot.x, mid_rot.y, mid_rot.z);
    bool ok = sulfur_vec3d_approx_equal(rotated, sulfur_vec3d_make(0.0, 0.0, 1.0), 1.0e-12, 1.0e-12) &&
              sulfur_vec3d_approx_equal(mid_rot,
                                        sulfur_vec3d_make(sqrt(0.5), sqrt(0.5), 0.0),
                                        1.0e-12, 1.0e-12);

    sulfur_math_context *ctx = NULL;
    if (sulfur_math_context_create(&ctx) != SULFUR_STATUS_SUCCESS) {
        return 1;
    }
    const uint64_t count = 524288U;
    sulfur_quatf *qs = malloc((size_t)count * sizeof(*qs));
    sulfur_vec3f *vs = malloc((size_t)count * sizeof(*vs));
    sulfur_vec3f *os = malloc((size_t)count * sizeof(*os));
    if (qs == NULL || vs == NULL || os == NULL) {
        free(qs); free(vs); free(os);
        sulfur_math_context_destroy(ctx);
        return 1;
    }
    sulfur_quatf qstep = {0};
    (void)sulfur_quatf_from_axis_angle(sulfur_vec3f_make(0.0f, 1.0f, 0.0f), 0.7f, &qstep);
    for (uint64_t i = 0U; i < count; ++i) {
        qs[i] = qstep;
        vs[i] = sulfur_vec3f_make((float)(i % 31U) * 0.1f, 1.0f, -0.5f);
    }
    sulfur_math_diagnostics diag = {0};
    for (uint32_t r = 0U; ok && r < 2U; ++r) {
        ok &= sulfur_quatf_batch_rotate_vec3(ctx, qs, vs, os, count) == SULFUR_STATUS_SUCCESS;
        (void)sulfur_math_last_diagnostics(ctx, &diag);
    }
    for (uint64_t i = 0U; ok && i < count; ++i) {
        sulfur_vec3f ref = {0};
        (void)sulfur_quatf_rotate_vec3(qs[i], vs[i], &ref);
        ok &= sulfur_vec3f_approx_equal(os[i], ref, 1.0e-5f, 1.0e-5f);
    }
    printf("Batch rotate (%" PRIu64 " vectors, FP32): path=%s, elapsed=%.6f s, devices=%zu\n",
           count, path_name(diag.path), diag.elapsed_seconds, diag.participating_devices);
    puts(ok ? "Verification: Passed" : "Verification: Failed");
    free(qs); free(vs); free(os);
    sulfur_math_context_destroy(ctx);
    return ok ? 0 : 1;
}
