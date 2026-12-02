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

/* Classical 4th-order Runge-Kutta ensemble ODE integrator.
 * Systems and parameter layouts:
 * - SULFUR_ODE_HARMONIC:        p[0]=omega; dy0/dt = y1, dy1/dt = -omega^2 * y0
 * - SULFUR_ODE_DAMPED_HARMONIC: p[0]=omega, p[1]=zeta;
 *                               dy0/dt = y1, dy1/dt = -2*zeta*omega*y1 - omega^2*y0
 * - SULFUR_ODE_LORENZ:          p[0]=sigma, p[1]=rho, p[2]=beta;
 *                               dy0/dt = sigma*(y1 - y0), dy1/dt = y0*(rho - y2) - y1,
 *                               dy2/dt = y0*y1 - beta*y2
 * - SULFUR_ODE_LOTKA_VOLTERRA:  p[0]=alpha, p[1]=beta, p[2]=delta, p[3]=gamma;
 *                               dy0/dt = alpha*y0 - beta*y0*y1, dy1/dt = delta*y0*y1 - gamma*y1
 * Unused state components have zero derivative and are preserved.
 * In-place execution (initial == out) is permitted; partial overlaps are rejected.
 * When steps == 0, initial is copied to out. */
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
