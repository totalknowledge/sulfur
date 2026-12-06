#ifndef SULFUR_FORMAT_H
#define SULFUR_FORMAT_H

#include <sulfur/format/image.h>
#include <sulfur/format/obj.h>
#include <sulfur/format/svg.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_visual sulfur_visual;

sulfur_status sulfur_visual_load(const char *location, sulfur_visual **visual);
sulfur_status sulfur_visual_load_memory(const void *data, size_t size, const char *source, sulfur_visual **visual);
const sulfur_svg *sulfur_visual_get_svg(const sulfur_visual *visual);
const sulfur_image *sulfur_visual_get_image(const sulfur_visual *visual);
void sulfur_visual_destroy(sulfur_visual *visual);

#ifdef __cplusplus
}
#endif

#endif
