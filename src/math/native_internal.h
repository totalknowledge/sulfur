#ifndef SULFUR_MATH_NATIVE_INTERNAL_H
#define SULFUR_MATH_NATIVE_INTERNAL_H

#include <sulfur/math.h>

bool sulfur_math_mul_u64(uint64_t a, uint64_t b, uint64_t *out);
bool sulfur_math_ranges_partial_overlap(const void *a, const void *b, uint64_t bytes);
bool sulfur_math_ranges_overlap(const void *a, uint64_t a_bytes,
                                const void *b, uint64_t b_bytes);
uint64_t sulfur_math_matrix_element_size(sulfur_math_type type);
bool sulfur_math_matrix_valid(const sulfur_matrix *matrix, uint64_t *elements, uint64_t *bytes);
uint32_t sulfur_math_fft_log2(uint64_t length);
void sulfur_math_fft_kernel_f32(const sulfur_complexf *in, sulfur_complexf *out,
                                uint64_t n, uint32_t log2_n, bool inverse);
void sulfur_math_fft_kernel_f64(const sulfur_complexd *in, sulfur_complexd *out,
                                uint64_t n, uint32_t log2_n, bool inverse);

#endif
