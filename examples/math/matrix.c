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

static bool run_gemm_case(sulfur_math_context *ctx, uint64_t m, uint64_t k, uint64_t n,
                          sulfur_math_type type)
{
    sulfur_matrix a = {0};
    sulfur_matrix b = {0};
    sulfur_matrix c = {0};
    sulfur_matrix ref = {0};
    if (sulfur_matrix_create(m, k, type, &a) != SULFUR_STATUS_SUCCESS ||
        sulfur_matrix_create(k, n, type, &b) != SULFUR_STATUS_SUCCESS ||
        sulfur_matrix_create(m, n, type, &c) != SULFUR_STATUS_SUCCESS ||
        sulfur_matrix_create(m, n, type, &ref) != SULFUR_STATUS_SUCCESS) {
        sulfur_matrix_destroy(&a); sulfur_matrix_destroy(&b);
        sulfur_matrix_destroy(&c); sulfur_matrix_destroy(&ref);
        return false;
    }
    for (uint64_t i = 0U; i < m * k; ++i) {
        const double v = (double)((i * 13U + 3U) % 23U) / 11.0 - 1.0;
        if (type == SULFUR_MATH_F64) { ((double *)a.data)[i] = v; }
        else { ((float *)a.data)[i] = (float)v; }
    }
    for (uint64_t i = 0U; i < k * n; ++i) {
        const double v = (double)((i * 7U + 5U) % 19U) / 13.0 - 0.7;
        if (type == SULFUR_MATH_F64) { ((double *)b.data)[i] = v; }
        else { ((float *)b.data)[i] = (float)v; }
    }
    sulfur_math_diagnostics diag = {0};
    bool ok = true;
    const uint32_t reps = m >= 256U ? 2U : 1U;
    for (uint32_t r = 0U; r < reps; ++r) {
        if (sulfur_matrix_multiply(ctx, &a, &b, &c) != SULFUR_STATUS_SUCCESS) {
            ok = false;
            break;
        }
        (void)sulfur_math_last_diagnostics(ctx, &diag);
    }
    if (ok) {
        ok = sulfur_matrix_multiply(NULL, &a, &b, &ref) == SULFUR_STATUS_SUCCESS;
    }
    if (ok) {
        const double tol = type == SULFUR_MATH_F64 ? 1.0e-9 : 1.0e-3;
        ok = sulfur_matrix_approx_equal(&c, &ref, tol, tol);
    }
    const double flops = 2.0 * (double)m * (double)k * (double)n;
    const double gflops = diag.elapsed_seconds > 0.0 ? flops / diag.elapsed_seconds / 1.0e9 : 0.0;
    printf("GEMM %" PRIu64 "x%" PRIu64 " * %" PRIu64 "x%" PRIu64 " (FP%u): path=%s, elapsed=%.6f s, "
           "%.2f GFLOP/s, devices=%zu, verified=%s\n",
           m, k, k, n, type == SULFUR_MATH_F64 ? 64U : 32U, path_name(diag.path),
           diag.elapsed_seconds, gflops, diag.participating_devices, ok ? "yes" : "NO");
    sulfur_matrix_destroy(&a); sulfur_matrix_destroy(&b);
    sulfur_matrix_destroy(&c); sulfur_matrix_destroy(&ref);
    return ok;
}

int main(void)
{
    puts("Sulfur Math: Matrix\n===================");
    const sulfur_mat3d m3 = {{
        4.0, 2.0, 1.0,
        1.0, 5.0, 2.0,
        2.0, 1.0, 6.0,
    }};
    sulfur_mat3d m3_inv = {0};
    if (sulfur_mat3d_inverse(m3, &m3_inv) != SULFUR_STATUS_SUCCESS) {
        return 1;
    }
    const sulfur_mat3d prod3 = sulfur_mat3d_multiply(m3, m3_inv);
    bool ok = sulfur_mat3d_approx_equal(prod3, sulfur_mat3d_identity(), 1.0e-12, 1.0e-12);
    printf("3x3 det=%.4f, trace=%.4f, M*M^-1==I: %s\n",
           sulfur_mat3d_determinant(m3), sulfur_mat3d_trace(m3), ok ? "yes" : "no");

    const sulfur_mat4d m4 = sulfur_transform_compose_f64(
        sulfur_transform_translation_f64(sulfur_vec3d_make(1.0, -2.0, 3.0)),
        sulfur_transform_rotate_z_f64(0.5));
    sulfur_mat4d m4_inv = {0};
    if (sulfur_mat4d_inverse(m4, &m4_inv) != SULFUR_STATUS_SUCCESS) {
        return 1;
    }
    ok &= sulfur_mat4d_approx_equal(sulfur_mat4d_multiply(m4, m4_inv),
                                    sulfur_mat4d_identity(), 1.0e-12, 1.0e-12);
    printf("4x4 det=%.4f, M*M^-1==I: %s\n\n",
           sulfur_mat4d_determinant(m4), ok ? "yes" : "no");

    sulfur_math_context *ctx = NULL;
    if (sulfur_math_context_create(&ctx) != SULFUR_STATUS_SUCCESS) {
        return 1;
    }

    ok &= run_gemm_case(ctx, 4U, 4U, 4U, SULFUR_MATH_F64);
    ok &= run_gemm_case(ctx, 37U, 53U, 29U, SULFUR_MATH_F64);
    ok &= run_gemm_case(ctx, 64U, 64U, 64U, SULFUR_MATH_F32);
    ok &= run_gemm_case(ctx, 256U, 256U, 256U, SULFUR_MATH_F32);
    ok &= run_gemm_case(ctx, 512U, 512U, 512U, SULFUR_MATH_F32);
    ok &= run_gemm_case(ctx, 1024U, 1024U, 1024U, SULFUR_MATH_F32);
    ok &= run_gemm_case(ctx, 512U, 512U, 512U, SULFUR_MATH_F64);

    const uint64_t batch = 262144U;
    sulfur_mat3f *ba = malloc((size_t)batch * sizeof(*ba));
    sulfur_mat3f *bb = malloc((size_t)batch * sizeof(*bb));
    sulfur_mat3f *bo = malloc((size_t)batch * sizeof(*bo));
    if (ba == NULL || bb == NULL || bo == NULL) {
        free(ba); free(bb); free(bo);
        sulfur_math_context_destroy(ctx);
        return 1;
    }
    for (uint64_t i = 0U; i < batch; ++i) {
        ba[i] = sulfur_mat3f_identity();
        bb[i] = sulfur_mat3f_identity();
        ba[i].m[1] = (float)(i % 17U) * 0.1f;
        bb[i].m[3] = (float)(i % 13U) * 0.2f;
    }
    sulfur_math_diagnostics diag = {0};
    for (uint32_t r = 0U; ok && r < 2U; ++r) {
        ok &= sulfur_mat3f_batch_multiply(ctx, ba, bb, bo, batch) == SULFUR_STATUS_SUCCESS;
        (void)sulfur_math_last_diagnostics(ctx, &diag);
    }
    for (uint64_t i = 0U; ok && i < batch; ++i) {
        ok &= sulfur_mat3f_approx_equal(bo[i], sulfur_mat3f_multiply(ba[i], bb[i]), 1.0e-5f, 1.0e-5f);
    }
    printf("Batched 3x3 mul (%" PRIu64 " pairs, FP32): path=%s, elapsed=%.6f s, devices=%zu\n",
           batch, path_name(diag.path), diag.elapsed_seconds, diag.participating_devices);

    puts(ok ? "Verification: Passed" : "Verification: Failed");
    free(ba); free(bb); free(bo);
    sulfur_math_context_destroy(ctx);
    return ok ? 0 : 1;
}
