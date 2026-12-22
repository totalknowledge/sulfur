#include <sulfur/video.h>

#include <limits.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

struct sulfur_video_frame {
    sulfur_video_frame_description desc;
    sulfur_video_plane planes[3];
    size_t plane_count;
    atomic_uint references;
    void *native;
    sulfur_video_native_release_function release;
    size_t (*read_planes)(void *, sulfur_video_plane[3]);
    sulfur_status (*transfer)(void *, void *);
    bool pooled;
};

struct sulfur_video_frame_pool {
    size_t capacity, slot_bytes;
    sulfur_video_frame *frames;
    unsigned char *storage;
};

sulfur_status sulfur_video_frame_layout(const sulfur_video_frame_description *desc, sulfur_video_plane planes[3],
    size_t *plane_count, size_t *bytes)
{
    if (!desc || !planes || !plane_count || !bytes || !desc->width || !desc->height ||
        desc->duration_ns > UINT64_MAX - desc->timestamp_ns) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t width = desc->width, height = desc->height;
    size_t count = 3, pixel_bytes = 1, chroma_width = width / 2 + width % 2;
    size_t chroma_height = height / 2 + height % 2, chroma_components = 1;
    switch (desc->format) {
        case SULFUR_VIDEO_RGB8: count = 1; pixel_bytes = 3; break;
        case SULFUR_VIDEO_RGBA8: count = 1; pixel_bytes = 4; break;
        case SULFUR_VIDEO_I420: break;
        case SULFUR_VIDEO_I422: chroma_height = height; break;
        case SULFUR_VIDEO_I444: chroma_width = width; chroma_height = height; break;
        case SULFUR_VIDEO_NV12: count = 2; chroma_components = 2; break;
        case SULFUR_VIDEO_I010: pixel_bytes = 2; break;
        case SULFUR_VIDEO_P010: pixel_bytes = 2; count = 2; chroma_components = 2; break;
        case SULFUR_VIDEO_I210: pixel_bytes = 2; chroma_height = height; break;
        case SULFUR_VIDEO_I410: pixel_bytes = 2; chroma_width = width; chroma_height = height; break;
        default: return SULFUR_STATUS_UNSUPPORTED;
    }
    if (width > SIZE_MAX / pixel_bytes || chroma_width > SIZE_MAX / (pixel_bytes * chroma_components)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_video_plane layout[3] = {
        {.stride = width * pixel_bytes, .rows = height},
        {.stride = chroma_width * pixel_bytes * chroma_components, .rows = chroma_height},
        {.stride = chroma_width * pixel_bytes, .rows = chroma_height},
    };
    size_t total = 0;
    for (size_t i = 0; i < count; ++i) {
        if (layout[i].rows > (SIZE_MAX - total) / layout[i].stride) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        total += layout[i].rows * layout[i].stride;
    }
    memset(planes, 0, sizeof(layout));
    memcpy(planes, layout, count * sizeof(*planes));
    *plane_count = count;
    *bytes = total;
    return SULFUR_STATUS_SUCCESS;
}

static void bind_frame(sulfur_video_frame *frame, const sulfur_video_frame_description *desc,
    sulfur_video_plane planes[3], size_t count, unsigned char *storage)
{
    frame->desc = *desc;
    frame->plane_count = count;
    for (size_t i = 0; i < count; ++i) {
        frame->planes[i] = planes[i];
        frame->planes[i].data = storage;
        storage += planes[i].stride * planes[i].rows;
    }
}

sulfur_status sulfur_video_frame_create(const sulfur_video_frame_description *desc, size_t max_bytes,
    sulfur_video_frame **frame)
{
    if (!frame) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *frame = NULL;
    sulfur_video_plane planes[3];
    size_t count, bytes;
    sulfur_status status = sulfur_video_frame_layout(desc, planes, &count, &bytes);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (bytes > max_bytes || bytes > SIZE_MAX - sizeof(**frame)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_video_frame *created = calloc(1, sizeof(*created) + bytes);
    if (!created) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    atomic_init(&created->references, 1);
    bind_frame(created, desc, planes, count, (unsigned char *)(created + 1));
    *frame = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_video_frame_wrap_native(const sulfur_video_frame_description *desc, void *native,
    sulfur_video_native_release_function release, sulfur_video_frame **frame)
{
    if (!native || !release || !frame) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *frame = NULL;
    sulfur_video_plane planes[3];
    size_t count, bytes;
    sulfur_status status = sulfur_video_frame_layout(desc, planes, &count, &bytes);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_video_frame *created = calloc(1, sizeof(*created));
    if (!created) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    atomic_init(&created->references, 1);
    created->desc = *desc;
    created->native = native;
    created->release = release;
    *frame = created;
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_video_frame_retain(sulfur_video_frame *frame)
{
    if (!frame) {
        return false;
    }
    unsigned references = atomic_load(&frame->references);
    while (references != 0 && references != UINT_MAX) {
        if (atomic_compare_exchange_weak(&frame->references, &references, references + 1)) {
            return true;
        }
    }
    return false;
}

sulfur_status sulfur_video_frame_wrap_storage(const sulfur_video_frame_description *desc, void *native,
    sulfur_video_native_release_function release, size_t (*read)(void *, sulfur_video_plane[3]),
    sulfur_status (*transfer)(void *, void *), sulfur_video_frame **frame)
{
    const sulfur_status status = sulfur_video_frame_wrap_native(desc, native, release, frame);
    if (status == SULFUR_STATUS_SUCCESS) {
        (*frame)->read_planes = read;
        (*frame)->transfer = transfer;
    }
    return status;
}

sulfur_status sulfur_video_frame_transfer_storage(const sulfur_video_frame *frame, void *destination)
{
    return frame && frame->transfer ? frame->transfer(frame->native, destination) : SULFUR_STATUS_UNSUPPORTED;
}

void sulfur_video_frame_release(sulfur_video_frame *frame)
{
    if (frame) {
        const bool pooled = frame->pooled;
        if (atomic_fetch_sub(&frame->references, 1) == 1 && !pooled) {
            if (frame->release) {
                frame->release(frame->native);
            }
            free(frame);
        }
    }
}

const sulfur_video_frame_description *sulfur_video_frame_get_description(const sulfur_video_frame *frame)
{
    return frame ? &frame->desc : NULL;
}

void *sulfur_video_frame_native(const sulfur_video_frame *frame)
{
    return frame ? frame->native : NULL;
}

size_t sulfur_video_frame_planes(const sulfur_video_frame *frame, sulfur_video_plane planes[3])
{
    if (!frame || !planes) {
        return 0;
    }
    if (frame->read_planes) {
        return frame->read_planes(frame->native, planes);
    }
    memcpy(planes, frame->planes, frame->plane_count * sizeof(*planes));
    return frame->plane_count;
}

sulfur_status sulfur_video_frame_pool_create(size_t capacity, size_t max_bytes, sulfur_video_frame_pool **pool)
{
    if (!pool || !capacity || capacity > SIZE_MAX / sizeof(sulfur_video_frame) || max_bytes / capacity < 2) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *pool = NULL;
    sulfur_video_frame_pool *created = calloc(1, sizeof(*created));
    if (!created) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->capacity = capacity;
    created->slot_bytes = (max_bytes / capacity) & ~(size_t)1;
    created->frames = calloc(capacity, sizeof(*created->frames));
    created->storage = malloc(capacity * created->slot_bytes);
    if (!created->frames || !created->storage) {
        free(created->storage);
        free(created->frames);
        free(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (size_t i = 0; i < capacity; ++i) {
        atomic_init(&created->frames[i].references, 0);
        created->frames[i].pooled = true;
    }
    *pool = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_video_frame_pool_acquire(sulfur_video_frame_pool *pool, const sulfur_video_frame_description *desc,
    sulfur_video_frame **frame)
{
    if (!pool || !frame) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *frame = NULL;
    sulfur_video_plane planes[3];
    size_t count, bytes;
    sulfur_status status = sulfur_video_frame_layout(desc, planes, &count, &bytes);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (bytes > pool->slot_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    for (size_t i = 0; i < pool->capacity; ++i) {
        sulfur_video_frame *candidate = &pool->frames[i];
        unsigned unused = 0;
        if (atomic_compare_exchange_strong(&candidate->references, &unused, 1)) {
            unsigned char *storage = pool->storage + i * pool->slot_bytes;
            memset(storage, 0, bytes);
            bind_frame(candidate, desc, planes, count, storage);
            *frame = candidate;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    return SULFUR_STATUS_RESOURCE_BUSY;
}

sulfur_status sulfur_video_frame_pool_destroy(sulfur_video_frame_pool *pool)
{
    if (!pool) {
        return SULFUR_STATUS_SUCCESS;
    }
    for (size_t i = 0; i < pool->capacity; ++i) {
        if (atomic_load(&pool->frames[i].references)) {
            return SULFUR_STATUS_RESOURCE_BUSY;
        }
    }
    free(pool->storage);
    free(pool->frames);
    free(pool);
    return SULFUR_STATUS_SUCCESS;
}
