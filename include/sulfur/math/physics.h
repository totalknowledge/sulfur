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

typedef enum sulfur_heat_boundary {
    SULFUR_HEAT_BC_DIRICHLET = 0,
    SULFUR_HEAT_BC_NEUMANN = 1,
} sulfur_heat_boundary;

sulfur_status sulfur_electrostatic_field_f32(sulfur_math_context *context,
                                             const sulfur_vec3f *charge_positions,
                                             const float *charges,
                                             uint32_t charge_count,
                                             const sulfur_vec3f *obs_positions,
                                             uint64_t obs_count,
                                             float k_e,
                                             float softening,
                                             sulfur_vec3f *field_out,
                                             float *potential_out);
sulfur_status sulfur_electrostatic_field_f64(sulfur_math_context *context,
                                             const sulfur_vec3d *charge_positions,
                                             const double *charges,
                                             uint32_t charge_count,
                                             const sulfur_vec3d *obs_positions,
                                             uint64_t obs_count,
                                             double k_e,
                                             double softening,
                                             sulfur_vec3d *field_out,
                                             double *potential_out);

sulfur_status sulfur_heat_diffusion_2d_f32(sulfur_math_context *context,
                                           const float *initial,
                                           float *out,
                                           uint32_t width,
                                           uint32_t height,
                                           float alpha,
                                           float dx,
                                           float dy,
                                           float dt,
                                           uint32_t steps,
                                           sulfur_heat_boundary boundary);
sulfur_status sulfur_heat_diffusion_2d_f64(sulfur_math_context *context,
                                           const double *initial,
                                           double *out,
                                           uint32_t width,
                                           uint32_t height,
                                           double alpha,
                                           double dx,
                                           double dy,
                                           double dt,
                                           uint32_t steps,
                                           sulfur_heat_boundary boundary);

#ifdef __cplusplus
}
#endif

#endif
