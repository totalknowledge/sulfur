#ifndef SULFUR_MATH_MATRIX_H
#define SULFUR_MATH_MATRIX_H

#include <sulfur/math/types.h>
#include <sulfur/math/vector.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_mat2f {
    float m[4];
} sulfur_mat2f;

typedef struct sulfur_mat2d {
    double m[4];
} sulfur_mat2d;

typedef struct sulfur_mat3f {
    float m[9];
} sulfur_mat3f;

typedef struct sulfur_mat3d {
    double m[9];
} sulfur_mat3d;

typedef struct sulfur_mat4f {
    float m[16];
} sulfur_mat4f;

typedef struct sulfur_mat4d {
    double m[16];
} sulfur_mat4d;

typedef struct sulfur_matrix {
    uint64_t rows;
    uint64_t cols;
    sulfur_math_type type;
    void *data;
    bool owned;
} sulfur_matrix;

sulfur_mat2f sulfur_mat2f_identity(void);
sulfur_mat2f sulfur_mat2f_add(sulfur_mat2f a, sulfur_mat2f b);
sulfur_mat2f sulfur_mat2f_sub(sulfur_mat2f a, sulfur_mat2f b);
sulfur_mat2f sulfur_mat2f_scale(sulfur_mat2f a, float s);
sulfur_mat2f sulfur_mat2f_component_mul(sulfur_mat2f a, sulfur_mat2f b);
sulfur_mat2f sulfur_mat2f_transpose(sulfur_mat2f a);
sulfur_vec2f sulfur_mat2f_mul_vec(sulfur_mat2f a, sulfur_vec2f v);
sulfur_mat2f sulfur_mat2f_mul(sulfur_mat2f a, sulfur_mat2f b);
float sulfur_mat2f_determinant(sulfur_mat2f a);
float sulfur_mat2f_trace(sulfur_mat2f a);
sulfur_status sulfur_mat2f_inverse(sulfur_mat2f a, sulfur_mat2f *out);
bool sulfur_mat2f_approx_equal(sulfur_mat2f a, sulfur_mat2f b, float abs_tol, float rel_tol);

sulfur_mat2d sulfur_mat2d_identity(void);
sulfur_mat2d sulfur_mat2d_add(sulfur_mat2d a, sulfur_mat2d b);
sulfur_mat2d sulfur_mat2d_sub(sulfur_mat2d a, sulfur_mat2d b);
sulfur_mat2d sulfur_mat2d_scale(sulfur_mat2d a, double s);
sulfur_mat2d sulfur_mat2d_component_mul(sulfur_mat2d a, sulfur_mat2d b);
sulfur_mat2d sulfur_mat2d_transpose(sulfur_mat2d a);
sulfur_vec2d sulfur_mat2d_mul_vec(sulfur_mat2d a, sulfur_vec2d v);
sulfur_mat2d sulfur_mat2d_mul(sulfur_mat2d a, sulfur_mat2d b);
double sulfur_mat2d_determinant(sulfur_mat2d a);
double sulfur_mat2d_trace(sulfur_mat2d a);
sulfur_status sulfur_mat2d_inverse(sulfur_mat2d a, sulfur_mat2d *out);
bool sulfur_mat2d_approx_equal(sulfur_mat2d a, sulfur_mat2d b, double abs_tol, double rel_tol);

sulfur_mat3f sulfur_mat3f_identity(void);
sulfur_mat3f sulfur_mat3f_add(sulfur_mat3f a, sulfur_mat3f b);
sulfur_mat3f sulfur_mat3f_sub(sulfur_mat3f a, sulfur_mat3f b);
sulfur_mat3f sulfur_mat3f_scale(sulfur_mat3f a, float s);
sulfur_mat3f sulfur_mat3f_component_mul(sulfur_mat3f a, sulfur_mat3f b);
sulfur_mat3f sulfur_mat3f_transpose(sulfur_mat3f a);
sulfur_vec3f sulfur_mat3f_mul_vec(sulfur_mat3f a, sulfur_vec3f v);
sulfur_mat3f sulfur_mat3f_mul(sulfur_mat3f a, sulfur_mat3f b);
float sulfur_mat3f_determinant(sulfur_mat3f a);
float sulfur_mat3f_trace(sulfur_mat3f a);
sulfur_status sulfur_mat3f_inverse(sulfur_mat3f a, sulfur_mat3f *out);
bool sulfur_mat3f_approx_equal(sulfur_mat3f a, sulfur_mat3f b, float abs_tol, float rel_tol);

sulfur_mat3d sulfur_mat3d_identity(void);
sulfur_mat3d sulfur_mat3d_add(sulfur_mat3d a, sulfur_mat3d b);
sulfur_mat3d sulfur_mat3d_sub(sulfur_mat3d a, sulfur_mat3d b);
sulfur_mat3d sulfur_mat3d_scale(sulfur_mat3d a, double s);
sulfur_mat3d sulfur_mat3d_component_mul(sulfur_mat3d a, sulfur_mat3d b);
sulfur_mat3d sulfur_mat3d_transpose(sulfur_mat3d a);
sulfur_vec3d sulfur_mat3d_mul_vec(sulfur_mat3d a, sulfur_vec3d v);
sulfur_mat3d sulfur_mat3d_mul(sulfur_mat3d a, sulfur_mat3d b);
double sulfur_mat3d_determinant(sulfur_mat3d a);
double sulfur_mat3d_trace(sulfur_mat3d a);
sulfur_status sulfur_mat3d_inverse(sulfur_mat3d a, sulfur_mat3d *out);
bool sulfur_mat3d_approx_equal(sulfur_mat3d a, sulfur_mat3d b, double abs_tol, double rel_tol);

sulfur_mat4f sulfur_mat4f_identity(void);
sulfur_mat4f sulfur_mat4f_add(sulfur_mat4f a, sulfur_mat4f b);
sulfur_mat4f sulfur_mat4f_sub(sulfur_mat4f a, sulfur_mat4f b);
sulfur_mat4f sulfur_mat4f_scale(sulfur_mat4f a, float s);
sulfur_mat4f sulfur_mat4f_component_mul(sulfur_mat4f a, sulfur_mat4f b);
sulfur_mat4f sulfur_mat4f_transpose(sulfur_mat4f a);
sulfur_vec4f sulfur_mat4f_mul_vec(sulfur_mat4f a, sulfur_vec4f v);
sulfur_mat4f sulfur_mat4f_mul(sulfur_mat4f a, sulfur_mat4f b);
float sulfur_mat4f_determinant(sulfur_mat4f a);
float sulfur_mat4f_trace(sulfur_mat4f a);
sulfur_status sulfur_mat4f_inverse(sulfur_mat4f a, sulfur_mat4f *out);
bool sulfur_mat4f_approx_equal(sulfur_mat4f a, sulfur_mat4f b, float abs_tol, float rel_tol);

sulfur_mat4d sulfur_mat4d_identity(void);
sulfur_mat4d sulfur_mat4d_add(sulfur_mat4d a, sulfur_mat4d b);
sulfur_mat4d sulfur_mat4d_sub(sulfur_mat4d a, sulfur_mat4d b);
sulfur_mat4d sulfur_mat4d_scale(sulfur_mat4d a, double s);
sulfur_mat4d sulfur_mat4d_component_mul(sulfur_mat4d a, sulfur_mat4d b);
sulfur_mat4d sulfur_mat4d_transpose(sulfur_mat4d a);
sulfur_vec4d sulfur_mat4d_mul_vec(sulfur_mat4d a, sulfur_vec4d v);
sulfur_mat4d sulfur_mat4d_mul(sulfur_mat4d a, sulfur_mat4d b);
double sulfur_mat4d_determinant(sulfur_mat4d a);
double sulfur_mat4d_trace(sulfur_mat4d a);
sulfur_status sulfur_mat4d_inverse(sulfur_mat4d a, sulfur_mat4d *out);
bool sulfur_mat4d_approx_equal(sulfur_mat4d a, sulfur_mat4d b, double abs_tol, double rel_tol);

sulfur_status sulfur_matrix_create(uint64_t rows, uint64_t cols, sulfur_math_type type,
                                   sulfur_matrix *matrix);
sulfur_status sulfur_matrix_view(uint64_t rows, uint64_t cols, sulfur_math_type type,
                                 void *data, sulfur_matrix *matrix);
void sulfur_matrix_destroy(sulfur_matrix *matrix);
sulfur_status sulfur_matrix_set_identity(sulfur_matrix *matrix);
sulfur_status sulfur_matrix_add(sulfur_math_context *context, const sulfur_matrix *a,
                                const sulfur_matrix *b, sulfur_matrix *out);
sulfur_status sulfur_matrix_sub(sulfur_math_context *context, const sulfur_matrix *a,
                                const sulfur_matrix *b, sulfur_matrix *out);
sulfur_status sulfur_matrix_scale(sulfur_math_context *context, const sulfur_matrix *a,
                                  double scalar, sulfur_matrix *out);
sulfur_status sulfur_matrix_component_mul(sulfur_math_context *context, const sulfur_matrix *a,
                                          const sulfur_matrix *b, sulfur_matrix *out);
sulfur_status sulfur_matrix_transpose(const sulfur_matrix *a, sulfur_matrix *out);
sulfur_status sulfur_matrix_mul_vec(const sulfur_matrix *a, const void *vec, void *out);
sulfur_status sulfur_matrix_multiply(sulfur_math_context *context, const sulfur_matrix *a,
                                     const sulfur_matrix *b, sulfur_matrix *out);
sulfur_status sulfur_matrix_determinant(const sulfur_matrix *a, double *out);
sulfur_status sulfur_matrix_trace(const sulfur_matrix *a, double *out);
sulfur_status sulfur_matrix_inverse(const sulfur_matrix *a, sulfur_matrix *out);
bool sulfur_matrix_approx_equal(const sulfur_matrix *a, const sulfur_matrix *b,
                                double abs_tol, double rel_tol);

sulfur_status sulfur_mat3f_batch_mul(sulfur_math_context *context, const sulfur_mat3f *a,
                                     const sulfur_mat3f *b, sulfur_mat3f *out, uint64_t count);
sulfur_status sulfur_mat3d_batch_mul(sulfur_math_context *context, const sulfur_mat3d *a,
                                     const sulfur_mat3d *b, sulfur_mat3d *out, uint64_t count);
sulfur_status sulfur_mat4f_batch_mul(sulfur_math_context *context, const sulfur_mat4f *a,
                                     const sulfur_mat4f *b, sulfur_mat4f *out, uint64_t count);
sulfur_status sulfur_mat4d_batch_mul(sulfur_math_context *context, const sulfur_mat4d *a,
                                     const sulfur_mat4d *b, sulfur_mat4d *out, uint64_t count);

/*
 * LU factorization with partial pivoting (P * A = L * U) for an N x N matrix.
 * - lu stores strict lower L (implicit unit diagonal) and upper U in row-major order.
 *   In-place (lu->data == a->data) is supported; partial overlap is rejected.
 * - pivots (length N) records the row-swap sequence: at step k (0 <= k < N), row k
 *   was exchanged with row pivots[k] (k <= pivots[k] < N).
 * - sign (optional, nullable) receives +1 for an even swap count or -1 for odd.
 * - Returns SULFUR_STATUS_INVALID_RANGE for singular or non-finite matrices.
 */
sulfur_status sulfur_matrix_lu_factor(sulfur_math_context *context, const sulfur_matrix *a,
                                      sulfur_matrix *lu, uint32_t *pivots, int32_t *sign);

/*
 * Solves (P * A) * X = P * B using a factored LU matrix and pivot swap array.
 * - b and x have shape N x nrhs (nrhs >= 1); in-place (b->data == x->data) is supported,
 *   partial overlap is rejected.
 * - Returns SULFUR_STATUS_INVALID_RANGE if U has a zero or non-finite diagonal entry.
 */
sulfur_status sulfur_matrix_lu_solve(sulfur_math_context *context, const sulfur_matrix *lu,
                                     const uint32_t *pivots, const sulfur_matrix *b,
                                     sulfur_matrix *x);

/*
 * Solves A * X = B for an N x N matrix A and N x nrhs RHS matrix B (nrhs >= 1) via
 * LU factorization with partial pivoting. Supports b->data == x->data.
 */
sulfur_status sulfur_matrix_solve(sulfur_math_context *context, const sulfur_matrix *a,
                                  const sulfur_matrix *b, sulfur_matrix *x);

/*
 * Blocked Cholesky factorization (A = L * L^T) for a symmetric positive-definite N x N matrix.
 * - l receives lower-triangular L with the strict upper triangle zeroed.
 *   In-place (l->data == a->data) is supported; partial overlap is rejected.
 * - Returns SULFUR_STATUS_INVALID_RANGE for non-symmetric (outside 1e-5 * scale for FP32
 *   or 1e-12 * scale for FP64), non-positive-definite, or non-finite matrices.
 */
sulfur_status sulfur_matrix_cholesky(sulfur_math_context *context, const sulfur_matrix *a,
                                     sulfur_matrix *l);

#ifdef __cplusplus
}
#endif

#endif
