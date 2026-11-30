#ifndef SULFUR_MATH_GEOMETRY_MESH_INTERNAL_H
#define SULFUR_MATH_GEOMETRY_MESH_INTERNAL_H

#include <sulfur/math/geometry.h>

enum { POSITION, NORMAL, TEXCOORD, COLOR, TANGENT, ATTRIBUTE_COUNT };
extern const size_t sulfur_geometry_attribute_widths[ATTRIBUTE_COUNT];

sulfur_status sulfur_geometry_allocate_array(size_t count, size_t width, size_t limit, size_t *allocated,
                                             void **output);
sulfur_status sulfur_geometry_allocate_vertices(uint32_t count, unsigned mask, size_t limit, size_t *allocated,
                                                sulfur_geometry_vertices *vertices);
void sulfur_geometry_free_vertices(sulfur_geometry_vertices vertices);

#endif
