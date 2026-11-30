#ifndef SULFUR_X3D_FIELDS_INTERNAL_H
#define SULFUR_X3D_FIELDS_INTERNAL_H

#include <locale.h>
#include <sulfur/format/x3d.h>

sulfur_status x3d_field_decode(sulfur_x3d_field *field, size_t max_values, locale_t locale,
    void *(*allocate)(void *, size_t), void *user);
bool x3d_node_types(const char *name, const char **container);
sulfur_x3d_field_type x3d_attribute_type(const char *node, const char *field);
bool x3d_number(const char *text, const char **end, locale_t locale, double *number);

#endif
