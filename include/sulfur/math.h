#ifndef SULFUR_MATH_H
#define SULFUR_MATH_H

/*
 * Sulfur Mathematics Library
 *
 * Link //:sulfur_math_native for scalar, vector, matrix, quaternion, transform,
 * coordinate and native geometry operations that take no execution context.
 * Context-taking operations, even when called with NULL, require //:sulfur.
 * Full computational modules such as reduction, solvers and physics also use //:sulfur.
 *
 * Conventions:
 * - Coordinate system: right-handed 3D Cartesian (+X right, +Y up, +Z out of page).
 * - Matrix storage: row-major (element (r, c) at index r * cols + c).
 * - Multiplication: column-vector convention (v' = M * v); matrix composition A * B
 *   applies B first and then A: (A * B) * v = A * (B * v).
 * - Angles: radians. Positive rotation follows the right-hand rule around the axis.
 * - Quaternions: (x, y, z, w) with vector part (x, y, z) and scalar part w; identity
 *   is (0, 0, 0, 1). Quaternion product q1 * q2 applies q2 first and then q1.
 * - Floating-point comparisons: approx_equal returns false for NaN, true for matching
 *   signed infinities, and checks |a - b| <= abs_tol + rel_tol * max(|a|, |b|).
 * - Numerical integrity: requested precision (FP32/FP64) is never silently reduced.
 *   In-place aliasing (output == input) is permitted for element-wise array ops;
 *   partial overlaps are rejected with SULFUR_STATUS_INVALID_ARGUMENT.
 * - Data residency: bulk operations operate on host-resident storage and reuse
 *   internal scheduler pipelines and device buffers across invocations on a context.
 *   Transparent cross-operation device-resident scheduling is not implemented.
 */

#include <sulfur/math/types.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum sulfur_math_execution_path {
    SULFUR_MATH_EXECUTION_NONE = 0,
    SULFUR_MATH_EXECUTION_NATIVE,
    SULFUR_MATH_EXECUTION_SCHEDULED,
} sulfur_math_execution_path;

typedef struct sulfur_math_diagnostics {
    sulfur_math_execution_path path;
    /* Complete public operation for multi-stage scheduled operations. */
    double elapsed_seconds;
    double initialization_seconds;
    double upload_seconds;
    double compute_host_seconds;
    double compute_device_seconds;
    double readback_seconds;
    size_t discovered_devices;
    size_t eligible_devices;
    size_t participating_devices;
    uint64_t partitions;
    uint64_t scheduled_stages;
    uint64_t buffer_allocations;
    uint64_t buffer_reuses;
    uint64_t worker_creations;
    uint64_t peak_allocated_bytes;
    /* Sums of per-device Sulfur allocations; shared physical memory may overlap. */
    uint64_t retained_allocated_bytes;
    uint64_t active_buffer_bytes;
    uint64_t cached_buffer_bytes;
    uint64_t staging_bytes;
    double buffer_setup_seconds;
    uint64_t queue_submissions;
    uint64_t dispatches;
    uint64_t memory_barriers;
    uint64_t upload_bytes;
    uint64_t readback_bytes;
    uint64_t cross_device_bytes;
    bool device_resident;
    uint32_t native_workers;
    double preparation_seconds;
    char variant[64];
    char exclusion_reason[128];
    char selection_reason[128];
} sulfur_math_diagnostics;

sulfur_status sulfur_math_context_create(sulfur_math_context **context);
void sulfur_math_context_destroy(sulfur_math_context *context);
sulfur_status sulfur_math_last_diagnostics(const sulfur_math_context *context,
                                           sulfur_math_diagnostics *diagnostics);

#ifdef __cplusplus
}
#endif

#include <sulfur/math/arithmetic.h>
#include <sulfur/math/vector.h>
#include <sulfur/math/matrix.h>
#include <sulfur/math/quaternion.h>
#include <sulfur/math/transform.h>
#include <sulfur/math/coordinate.h>
#include <sulfur/math/reduction.h>
#include <sulfur/math/physics.h>
#include <sulfur/math/geometry.h>
#include <sulfur/math/statistics.h>
#include <sulfur/math/sort.h>
#include <sulfur/math/convolution.h>
#include <sulfur/math/fractal.h>
#include <sulfur/math/fft.h>
#include <sulfur/math/ode.h>
#include <sulfur/math/compaction.h>
#include <sulfur/math/hash.h>
#include <sulfur/math/spherical_harmonics.h>

#ifdef __cplusplus
extern "C" {
#endif

struct sulfur_math_executor {
    sulfur_math_context *context;
    sulfur_status (*matrix_multiply)(sulfur_math_context *, const sulfur_matrix *, const sulfur_matrix *, sulfur_matrix *);
    sulfur_status (*fft_f32)(sulfur_math_context *, const sulfur_complexf *, sulfur_complexf *,
                             uint64_t, uint64_t, sulfur_fft_direction);
    sulfur_status (*intersect_triangles_f64)(sulfur_math_context *, const sulfur_rayd *, uint64_t,
                                            const sulfur_triangled *, uint32_t, sulfur_ray_hitd *);
};

const sulfur_math_executor *sulfur_math_context_executor(sulfur_math_context *context);

#ifdef __cplusplus
}
#endif

#endif
