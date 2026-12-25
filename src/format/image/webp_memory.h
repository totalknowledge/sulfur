#ifndef SULFUR_FORMAT_IMAGE_WEBP_MEMORY_H
#define SULFUR_FORMAT_IMAGE_WEBP_MEMORY_H

#include <stddef.h>
#include <stdlib.h>

void *sulfur_webp_malloc(size_t size);
void *sulfur_webp_calloc(size_t count, size_t width);
void sulfur_webp_free(void *pointer);

#define malloc(size) sulfur_webp_malloc(size)
#define calloc(count, width) sulfur_webp_calloc(count, width)
#define free(pointer) sulfur_webp_free(pointer)

#endif
