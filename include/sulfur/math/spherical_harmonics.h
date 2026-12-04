#ifndef SULFUR_MATH_SPHERICAL_HARMONICS_H
#define SULFUR_MATH_SPHERICAL_HARMONICS_H

#include <sulfur/math/types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SULFUR_SPHERICAL_HARMONICS_MAX_DEGREE 15U

sulfur_status sulfur_legendre_polynomial_f64(uint32_t degree, double x, double *value);
sulfur_status sulfur_associated_legendre_f64(uint32_t max_degree, double x, double *values);
sulfur_status sulfur_real_spherical_harmonics_f64(uint32_t max_degree, double azimuth, double elevation,
                                                  double *values);
sulfur_status sulfur_real_spherical_harmonics_rotation_f64(uint32_t max_degree, const double rotation[9],
                                                           double *blocks);

#ifdef __cplusplus
}
#endif

#endif
