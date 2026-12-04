#include <sulfur/math/convolution.h>

#include <math.h>
#include <stdlib.h>

static const double SULFUR_FIR_PI = 3.14159265358979323846264338327950288;

sulfur_status sulfur_fir_lowpass_f64(uint32_t taps, double normalized_cutoff, double *coeffs)
{
    if (coeffs == NULL || taps == 0U || !isfinite(normalized_cutoff) ||
        normalized_cutoff <= 0.0 || normalized_cutoff >= 0.5) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (taps == 1U) {
        coeffs[0] = 1.0;
        return SULFUR_STATUS_SUCCESS;
    }
    const double center = 0.5 * (double)(taps - 1U);
    const double inv_span = 1.0 / (double)(taps - 1U);
    double sum = 0.0;
    for (uint32_t k = 0U; k < taps; ++k) {
        const double n = (double)k - center;
        double h = 0.0;
        if (fabs(n) < 1.0e-15) {
            h = 2.0 * normalized_cutoff;
        } else {
            h = sin(2.0 * SULFUR_FIR_PI * normalized_cutoff * n) / (SULFUR_FIR_PI * n);
        }
        const double w = 0.54 - 0.46 * cos(2.0 * SULFUR_FIR_PI * (double)k * inv_span);
        const double v = h * w;
        coeffs[k] = v;
        sum += v;
    }
    if (!isfinite(sum) || fabs(sum) < 1.0e-15) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t k = 0U; k < taps; ++k) {
        coeffs[k] /= sum;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_fir_lowpass_f32(uint32_t taps, float normalized_cutoff, float *coeffs)
{
    if (coeffs == NULL || taps == 0U || !isfinite(normalized_cutoff) ||
        normalized_cutoff <= 0.0f || normalized_cutoff >= 0.5f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double *tmp = malloc((size_t)taps * sizeof(double));
    if (tmp == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_status status = sulfur_fir_lowpass_f64(taps, (double)normalized_cutoff, tmp);
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t k = 0U; k < taps; ++k) {
            coeffs[k] = (float)tmp[k];
        }
    }
    free(tmp);
    return status;
}

sulfur_status sulfur_fir_highpass_f64(uint32_t taps, double normalized_cutoff, double *coeffs)
{
    if (coeffs == NULL || taps < 2U || !isfinite(normalized_cutoff) ||
        normalized_cutoff <= 0.0 || normalized_cutoff >= 0.5) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if ((taps & 1U) != 0U) {
        const sulfur_status status = sulfur_fir_lowpass_f64(taps, normalized_cutoff, coeffs);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        for (uint32_t k = 0U; k < taps; ++k) {
            coeffs[k] = -coeffs[k];
        }
        coeffs[taps / 2U] += 1.0;
        return SULFUR_STATUS_SUCCESS;
    }
    const double complement_cutoff = 0.5 - normalized_cutoff;
    const sulfur_status status = sulfur_fir_lowpass_f64(taps, complement_cutoff, coeffs);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    for (uint32_t k = 1U; k < taps; k += 2U) {
        coeffs[k] = -coeffs[k];
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_fir_highpass_f32(uint32_t taps, float normalized_cutoff, float *coeffs)
{
    if (coeffs == NULL || taps < 2U || !isfinite(normalized_cutoff) ||
        normalized_cutoff <= 0.0f || normalized_cutoff >= 0.5f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double *tmp = malloc((size_t)taps * sizeof(double));
    if (tmp == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_status status = sulfur_fir_highpass_f64(taps, (double)normalized_cutoff, tmp);
    if (status == SULFUR_STATUS_SUCCESS) {
        for (uint32_t k = 0U; k < taps; ++k) {
            coeffs[k] = (float)tmp[k];
        }
    }
    free(tmp);
    return status;
}
