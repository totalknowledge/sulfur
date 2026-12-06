#ifndef SULFUR_MATH_ODE_H
#define SULFUR_MATH_ODE_H

#include <sulfur/math/types.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum sulfur_ode_system {
    SULFUR_ODE_HARMONIC = 0,
    SULFUR_ODE_DAMPED_HARMONIC = 1,
    SULFUR_ODE_LORENZ = 2,
    SULFUR_ODE_LOTKA_VOLTERRA = 3,
} sulfur_ode_system;

typedef struct sulfur_ode_statef {
    float y[4];
} sulfur_ode_statef;

typedef struct sulfur_ode_stated {
    double y[4];
} sulfur_ode_stated;

typedef struct sulfur_ode_paramsf {
    float p[4];
} sulfur_ode_paramsf;

typedef struct sulfur_ode_paramsd {
    double p[4];
} sulfur_ode_paramsd;

sulfur_status sulfur_ode_rk4_f32(sulfur_math_context *context,
                                 sulfur_ode_system system,
                                 const sulfur_ode_statef *initial,
                                 const sulfur_ode_paramsf *params,
                                 sulfur_ode_statef *out,
                                 uint64_t trajectory_count,
                                 float dt,
                                 uint32_t steps);

sulfur_status sulfur_ode_rk4_f64(sulfur_math_context *context,
                                 sulfur_ode_system system,
                                 const sulfur_ode_stated *initial,
                                 const sulfur_ode_paramsd *params,
                                 sulfur_ode_stated *out,
                                 uint64_t trajectory_count,
                                 double dt,
                                 uint32_t steps);

#ifdef __cplusplus
}
#endif

#endif
