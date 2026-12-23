#include <sulfur/video.h>

#include <assert.h>
#include <stdlib.h>

static void release_native(void *native)
{
    ++*(int *)native;
}

int main(void)
{
    const struct {
        sulfur_video_pixel_format format;
        size_t count, bytes, luma, chroma;
    } cases[] = {
        {SULFUR_VIDEO_RGB8, 1, 105, 15, 0},
        {SULFUR_VIDEO_RGBA8, 1, 140, 20, 0},
        {SULFUR_VIDEO_I420, 3, 59, 5, 3},
        {SULFUR_VIDEO_I422, 3, 77, 5, 3},
        {SULFUR_VIDEO_I444, 3, 105, 5, 5},
        {SULFUR_VIDEO_NV12, 2, 59, 5, 6},
        {SULFUR_VIDEO_I010, 3, 118, 10, 6},
        {SULFUR_VIDEO_P010, 2, 118, 10, 12},
        {SULFUR_VIDEO_I210, 3, 154, 10, 6},
        {SULFUR_VIDEO_I410, 3, 210, 10, 10},
    };
    sulfur_video_frame_description desc = {.width = 5, .height = 7, .timestamp_ns = 10, .duration_ns = 20};
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        sulfur_video_plane planes[3];
        size_t count, bytes;
        desc.format = cases[i].format;
        assert(sulfur_video_frame_layout(&desc, planes, &count, &bytes) == SULFUR_STATUS_SUCCESS);
        assert(count == cases[i].count && bytes == cases[i].bytes);
        assert(planes[0].stride == cases[i].luma && planes[1].stride == cases[i].chroma);
    }
    sulfur_video_frame *frame = NULL, *extra = NULL;
    sulfur_video_frame_pool *pool = NULL;
    assert(sulfur_video_frame_create(&desc, 209, &frame) == SULFUR_STATUS_INVALID_RANGE && !frame);
    assert(sulfur_video_frame_pool_create(1, 210, &pool) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_video_frame_pool_acquire(pool, &desc, &frame) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_video_frame_retain(frame));
    sulfur_video_frame_release(frame);
    assert(sulfur_video_frame_pool_acquire(pool, &desc, &extra) == SULFUR_STATUS_RESOURCE_BUSY && !extra);
    assert(sulfur_video_frame_pool_destroy(pool) == SULFUR_STATUS_RESOURCE_BUSY);
    sulfur_video_frame_release(frame);
    assert(sulfur_video_frame_pool_acquire(pool, &desc, &frame) == SULFUR_STATUS_SUCCESS);
    sulfur_video_frame_release(frame);
    assert(sulfur_video_frame_pool_destroy(pool) == SULFUR_STATUS_SUCCESS);
    int released = 0;
    assert(sulfur_video_frame_wrap_native(&desc, &released, release_native, &frame) == SULFUR_STATUS_SUCCESS);
    assert(sulfur_video_frame_native(frame) == &released && sulfur_video_frame_retain(frame));
    sulfur_video_frame_release(frame);
    assert(!released);
    sulfur_video_frame_release(frame);
    assert(released == 1);
    desc.timestamp_ns = UINT64_MAX;
    assert(sulfur_video_frame_create(&desc, 210, &frame) == SULFUR_STATUS_INVALID_ARGUMENT && !frame);
    return EXIT_SUCCESS;
}
