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
    puts("Sulfur Math: Transform\n======================");
    const sulfur_mat4d t = sulfur_transform_translation_f64(sulfur_vec3d_make(10.0, 20.0, 30.0));
    const sulfur_mat4d r = sulfur_transform_rotate_z_f64(SULFUR_MATH_PI_F64 * 0.5);
    const sulfur_mat4d s = sulfur_transform_scale_uniform_f64(2.0);
    const sulfur_mat4d trs = sulfur_transform_compose_f64(t, sulfur_transform_compose_f64(r, s));

    sulfur_vec3d pt = {0};
    if (sulfur_transform_point_f64(trs, sulfur_vec3d_make(1.0, 0.0, 0.0), &pt) !=
        SULFUR_STATUS_SUCCESS) {
        return 1;
    }
    const sulfur_vec3d dir = sulfur_transform_direction_f64(trs, sulfur_vec3d_make(1.0, 0.0, 0.0));
    printf("TRS * point(1,0,0) = (%.3f, %.3f, %.3f)\n", pt.x, pt.y, pt.z);
    printf("TRS * dir(1,0,0)   = (%.3f, %.3f, %.3f)\n", dir.x, dir.y, dir.z);
    bool ok = sulfur_vec3d_approx_equal(pt, sulfur_vec3d_make(10.0, 22.0, 30.0), 1.0e-12, 1.0e-12) &&
              sulfur_vec3d_approx_equal(dir, sulfur_vec3d_make(0.0, 2.0, 0.0), 1.0e-12, 1.0e-12);

    sulfur_math_context *ctx = NULL;
    if (sulfur_math_context_create(&ctx) != SULFUR_STATUS_SUCCESS) {
        return 1;
    }
    const uint64_t count = 1048576U;
    sulfur_vec3f *pts = malloc((size_t)count * sizeof(*pts));
    sulfur_vec3f *out = malloc((size_t)count * sizeof(*out));
    if (pts == NULL || out == NULL) {
        free(pts); free(out);
        sulfur_math_context_destroy(ctx);
        return 1;
    }
    for (uint64_t i = 0U; i < count; ++i) {
        pts[i] = sulfur_vec3f_make((float)(i % 100U) * 0.25f, (float)((i / 100U) % 100U) * 0.25f,
                                   1.0f);
    }
    const sulfur_mat4f m = sulfur_transform_compose_f32(
        sulfur_transform_translation_f32(sulfur_vec3f_make(3.0f, -4.0f, 5.0f)),
        sulfur_transform_rotate_y_f32(0.4f));
    sulfur_math_diagnostics diag = {0};
    sulfur_vec3f *native = malloc((size_t)count * sizeof(*native));
    ok &= native != NULL && sulfur_transform_points_f32(NULL, m, pts, native, count) == SULFUR_STATUS_SUCCESS;
    for (uint32_t rep = 0U; ok && rep < 2U; ++rep) {
        ok &= sulfur_transform_points_f32(ctx, m, pts, out, count) == SULFUR_STATUS_SUCCESS;
        (void)sulfur_math_last_diagnostics(ctx, &diag);
    }
    for (uint64_t i = 0U; ok && i < count; ++i) {
        sulfur_vec3f ref = {0};
        (void)sulfur_transform_point_f32(m, pts[i], &ref);
        ok &= sulfur_vec3f_approx_equal(out[i], ref, 1.0e-4f, 1.0e-4f) &&
              sulfur_vec3f_approx_equal(out[i], native[i], 1.0e-4f, 1.0e-4f);
    }
    printf("Bulk point transform (%" PRIu64 " points, FP32): path=%s, elapsed=%.6f s, "
           "rate=%.2f Mpts/s, devices=%zu, partitions=%" PRIu64 ", upload=%.6f s, readback=%.6f s\n",
           count, path_name(diag.path), diag.elapsed_seconds,
           diag.elapsed_seconds > 0.0 ? (double)count / diag.elapsed_seconds / 1.0e6 : 0.0,
           diag.participating_devices, diag.partitions, diag.upload_seconds, diag.readback_seconds);
    puts(ok ? "Scalar, native batch, and selected batch agree." : "Verification failed.");
    free(native); free(pts); free(out);
    sulfur_math_context_destroy(ctx);
    return ok ? 0 : 1;
}
