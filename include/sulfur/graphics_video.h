#ifndef SULFUR_GRAPHICS_VIDEO_H
#define SULFUR_GRAPHICS_VIDEO_H

#include <sulfur/graphics.h>
#include <sulfur/video.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_graphics_video sulfur_graphics_video;

sulfur_status sulfur_graphics_video_create(sulfur_graphics_context *context,
    uint32_t width, uint32_t height, sulfur_graphics_video **video);
void sulfur_graphics_video_destroy(sulfur_graphics_video *video);
sulfur_status sulfur_graphics_video_update(sulfur_graphics_video *video, const sulfur_video_frame *frame);
sulfur_graphics_texture *sulfur_graphics_video_texture(sulfur_graphics_video *video);
sulfur_status sulfur_graphics_video_capture(sulfur_graphics_video *video,
    sulfur_graphics_target *target, sulfur_video_frame *destination);
sulfur_video_capture_source sulfur_graphics_video_capture_source(sulfur_graphics_video *video,
    sulfur_graphics_target *target);

#ifdef __cplusplus
}
#endif

#endif
