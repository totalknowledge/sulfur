#ifndef SULFUR_MATH_TYPES_H
#define SULFUR_MATH_TYPES_H

#include <sulfur/status.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum sulfur_math_type {
    SULFUR_MATH_I32 = 0,
    SULFUR_MATH_U32,
    SULFUR_MATH_I64,
    SULFUR_MATH_U64,
    SULFUR_MATH_F32,
    SULFUR_MATH_F64,
} sulfur_math_type;

typedef struct sulfur_math_context sulfur_math_context;
typedef struct sulfur_math_executor sulfur_math_executor;

#endif
