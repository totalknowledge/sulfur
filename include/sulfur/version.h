#ifndef SULFUR_VERSION_H
#define SULFUR_VERSION_H

#ifdef __cplusplus
extern "C" {
#endif

#define SULFUR_VERSION_MAJOR 0
#define SULFUR_VERSION_YEAR 26
#define SULFUR_VERSION_MONTH 12
#define SULFUR_VERSION_DAY 2
#define SULFUR_VERSION_STRING "0.26.1202"

const char *sulfur_version_string(void);
unsigned int sulfur_version_major(void);
unsigned int sulfur_version_year(void);
unsigned int sulfur_version_month(void);
unsigned int sulfur_version_day(void);

#ifdef __cplusplus
}
#endif

#endif
