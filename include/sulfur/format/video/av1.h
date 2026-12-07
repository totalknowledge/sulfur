#ifndef SULFUR_FORMAT_VIDEO_AV1_H
#define SULFUR_FORMAT_VIDEO_AV1_H

#include <sulfur/video.h>

#ifdef __cplusplus
extern "C" {
#endif

const sulfur_video_backend *sulfur_video_av1_software_backend(void);
sulfur_status sulfur_video_av1_context_create(sulfur_video_context **context);

#ifdef __cplusplus
}
#endif

#endif
