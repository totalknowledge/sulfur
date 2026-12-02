#ifndef SULFUR_MATH_FRACTAL_H
#define SULFUR_MATH_FRACTAL_H

#include <sulfur/math/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Pixel centers cover the half-open rectangle [min_x,max_x) x [min_y,max_y).
 * Each output is the first iteration at which |z|² > 4, or max_iterations.
 * Output is row-major and must contain width*height elements. */
sulfur_status sulfur_mandelbrot_f32(sulfur_math_context *context, uint32_t width,
                                    uint32_t height, float min_x, float max_x,
                                    float min_y, float max_y, uint32_t max_iterations,
                                    uint32_t *iterations);
sulfur_status sulfur_mandelbrot_f64(sulfur_math_context *context, uint32_t width,
                                    uint32_t height, double min_x, double max_x,
                                    double min_y, double max_y, uint32_t max_iterations,
                                    uint32_t *iterations);

#ifdef __cplusplus
}
#endif

#endif
