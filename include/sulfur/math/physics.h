#ifndef SULFUR_MATH_PHYSICS_H
#define SULFUR_MATH_PHYSICS_H

#include <sulfur/math.h>
#include <sulfur/math/vector.h>

#ifdef __cplusplus
extern "C" {
#endif

sulfur_status sulfur_nbody_step_f32(sulfur_math_context *context, uint64_t count,
                                    sulfur_vec3f *positions, sulfur_vec3f *velocities,
                                    const float *masses, float g, float softening,
                                    float dt, uint32_t steps);
sulfur_status sulfur_nbody_step_f64(sulfur_math_context *context, uint64_t count,
                                    sulfur_vec3d *positions, sulfur_vec3d *velocities,
                                    const double *masses, double g, double softening,
                                    double dt, uint32_t steps);

#ifdef __cplusplus
}
#endif

#endif
