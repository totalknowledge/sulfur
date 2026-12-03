#ifndef SULFUR_VERSION_H
#define SULFUR_VERSION_H

#ifdef __cplusplus
extern "C" {
#endif

#include <sulfur/version_values.h>

const char *sulfur_version_string(void);
unsigned int sulfur_version_major(void);
unsigned int sulfur_version_year(void);
unsigned int sulfur_version_month(void);
unsigned int sulfur_version_day(void);

#ifdef __cplusplus
}
#endif

#endif
