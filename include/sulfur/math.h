#ifndef SULFUR_MATH_H
#define SULFUR_MATH_H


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
