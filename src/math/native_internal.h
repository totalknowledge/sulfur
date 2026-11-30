#ifndef SULFUR_MATH_NATIVE_INTERNAL_H
#define SULFUR_MATH_NATIVE_INTERNAL_H

#include <sulfur/math.h>

bool sulfur_math_mul_u64(uint64_t a, uint64_t b, uint64_t *out);
bool sulfur_math_ranges_partial_overlap(const void *a, const void *b, uint64_t bytes);
bool sulfur_math_ranges_overlap(const void *a, uint64_t a_bytes,
                                const void *b, uint64_t b_bytes);
uint64_t sulfur_math_matrix_element_size(sulfur_math_type type);
bool sulfur_math_matrix_valid(const sulfur_matrix *matrix, uint64_t *elements, uint64_t *bytes);

#endif
