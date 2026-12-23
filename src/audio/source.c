#include "audio_internal.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

enum { GENERATOR_CHUNK_FRAMES = 256 };

struct sulfur_audio_source {
    sulfur_audio_resource *resource;
    sulfur_audio_buffer_view samples;
    sulfur_audio_generate_function generate;
    void *user;
    sulfur_audio_buffer *scratch;
    sulfur_audio_buffer_view scratch_view;
    sulfur_audio_format format;
    uint64_t position;
    uint64_t loop_first, loop_end;
    bool looping, reverse;
    sulfur_audio_buffer *queue;
    sulfur_audio_buffer_view queue_view;
    size_t queue_capacity;
    atomic_uint_least64_t queue_read;
    atomic_uint_least64_t queue_write;
    atomic_bool queue_ended;
    uint64_t starved;
};

sulfur_status sulfur_audio_source_create_resource(const sulfur_audio_resource *resource, sulfur_audio_source **source)
{
    if (source != NULL) {
        *source = NULL;
    }
    if (resource == NULL || source == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_source *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = sulfur_audio_resource_retain(resource, &created->resource);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        return status;
    }
    sulfur_audio_resource_get_view(created->resource, &created->samples);
    created->format = created->samples.format;
    created->loop_end = created->samples.frames;
    *source = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_source_create_generator(const sulfur_audio_format *format, sulfur_audio_generate_function generate,
                                                   void *user, sulfur_audio_source **source)
{
    if (source != NULL) {
        *source = NULL;
    }
    if (format == NULL || generate == NULL || source == NULL ||
        sulfur_audio_format_validate(format) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_source *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = sulfur_audio_buffer_create(format, GENERATOR_CHUNK_FRAMES, &created->scratch);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        return status;
    }
    sulfur_audio_buffer_get_view(created->scratch, &created->scratch_view);
    created->generate = generate;
    created->user = user;
    created->format = *format;
    *source = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_source_create_stream(const sulfur_audio_format *format, size_t queue_frames,
                                                sulfur_audio_source **source)
{
    if (source != NULL) {
        *source = NULL;
    }
    if (format == NULL || source == NULL || queue_frames == 0U ||
        sulfur_audio_format_validate(format) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_source *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = sulfur_audio_buffer_create(format, queue_frames, &created->queue);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        return status;
    }
    sulfur_audio_buffer_get_view(created->queue, &created->queue_view);
    created->queue_capacity = queue_frames;
    created->format = *format;
    atomic_init(&created->queue_read, 0U);
    atomic_init(&created->queue_write, 0U);
    atomic_init(&created->queue_ended, false);
    *source = created;
    return SULFUR_STATUS_SUCCESS;
}

static bool streamed(const sulfur_audio_source *source)
{
    return source != NULL && source->queue != NULL;
}

static sulfur_status queue_copy(const sulfur_audio_source *source, const sulfur_audio_buffer_view *view,
                                size_t view_frame, uint64_t position, size_t frames, bool into_queue)
{
    size_t done = 0U;
    while (done < frames) {
        size_t start = (size_t)((position + done) % source->queue_capacity);
        size_t count = frames - done;
        if (count > source->queue_capacity - start) {
            count = source->queue_capacity - start;
        }
        sulfur_audio_buffer_view ring;
        sulfur_audio_buffer_view other;
        sulfur_status status = sulfur_audio_buffer_view_slice(&source->queue_view, start, count, &ring);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_audio_buffer_view_slice(view, view_frame + done, count, &other);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = into_queue ? sulfur_audio_buffer_view_convert(&other, &ring)
                                : sulfur_audio_buffer_view_convert(&ring, &other);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        done += count;
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool same_channels(const sulfur_audio_format *first, const sulfur_audio_format *second)
{
    return first->sample_rate == second->sample_rate && first->channel_count == second->channel_count &&
           memcmp(first->channels, second->channels, first->channel_count * sizeof(first->channels[0])) == 0;
}

sulfur_status sulfur_audio_source_stream_writable(const sulfur_audio_source *source, size_t *frames)
{
    if (!streamed(source) || frames == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t write = atomic_load_explicit(&source->queue_write, memory_order_relaxed);
    uint64_t read = atomic_load_explicit(&source->queue_read, memory_order_acquire);
    *frames = source->queue_capacity - (size_t)(write - read);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_source_stream_write(sulfur_audio_source *source, const sulfur_audio_buffer_view *samples,
                                               size_t *frames_written)
{
    if (frames_written != NULL) {
        *frames_written = 0U;
    }
    if (!streamed(source) || samples == NULL || frames_written == NULL ||
        atomic_load_explicit(&source->queue_ended, memory_order_relaxed)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_audio_buffer_view_validate(samples);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (!same_channels(&samples->format, &source->format)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    uint64_t write = atomic_load_explicit(&source->queue_write, memory_order_relaxed);
    uint64_t read = atomic_load_explicit(&source->queue_read, memory_order_acquire);
    size_t space = source->queue_capacity - (size_t)(write - read);
    size_t frames = samples->frames < space ? samples->frames : space;
    if (frames > 0U) {
        status = queue_copy(source, samples, 0U, write, frames, true);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    atomic_store_explicit(&source->queue_write, write + frames, memory_order_release);
    *frames_written = frames;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_source_stream_end(sulfur_audio_source *source)
{
    if (!streamed(source)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    atomic_store_explicit(&source->queue_ended, true, memory_order_release);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_source_stream_clear(sulfur_audio_source *source)
{
    if (!streamed(source)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t write = atomic_load_explicit(&source->queue_write, memory_order_acquire);
    atomic_store_explicit(&source->queue_read, write, memory_order_release);
    atomic_store_explicit(&source->queue_ended, false, memory_order_relaxed);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_source_stream_starved(const sulfur_audio_source *source, uint64_t *frames)
{
    if (!streamed(source) || frames == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *frames = source->starved;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_audio_source_destroy(sulfur_audio_source *source)
{
    if (source == NULL) {
        return;
    }
    sulfur_audio_resource_destroy(source->resource);
    sulfur_audio_buffer_destroy(source->queue);
    sulfur_audio_buffer_destroy(source->scratch);
    free(source);
}

sulfur_status sulfur_audio_source_get_format(const sulfur_audio_source *source, sulfur_audio_format *format)
{
    if (source == NULL || format == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *format = source->format;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_source_set_looping(sulfur_audio_source *source, bool looping)
{
    if (source == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (source->resource == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    source->looping = looping;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_source_set_loop_region(sulfur_audio_source *source, uint64_t first, uint64_t end)
{
    if (source == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (source->resource == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (end == 0) {
        end = source->samples.frames;
    }
    if (first >= end || end > source->samples.frames) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    source->loop_first = first;
    source->loop_end = end;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_source_seek(sulfur_audio_source *source, uint64_t frame)
{
    if (source == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (source->resource != NULL && frame > source->samples.frames) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (streamed(source) && frame > source->position) {
        uint64_t read = atomic_load_explicit(&source->queue_read, memory_order_relaxed);
        uint64_t write = atomic_load_explicit(&source->queue_write, memory_order_acquire);
        uint64_t skipped = frame - source->position < write - read ? frame - source->position : write - read;
        atomic_store_explicit(&source->queue_read, read + skipped, memory_order_release);
    }
    source->position = frame;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status copy_frames(const sulfur_audio_buffer_view *from, size_t from_frame,
                                 const sulfur_audio_buffer_view *to, size_t to_frame, size_t frames)
{
    sulfur_audio_buffer_view source_part;
    sulfur_audio_buffer_view destination_part;
    sulfur_status status = sulfur_audio_buffer_view_slice(from, from_frame, frames, &source_part);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_buffer_view_slice(to, to_frame, frames, &destination_part);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_buffer_view_convert(&source_part, &destination_part);
    }
    return status;
}

static sulfur_status read_resource(sulfur_audio_source *source, const sulfur_audio_buffer_view *destination,
                                   size_t *frames_read)
{
    size_t done = 0U;
    const uint64_t end = source->looping ? source->loop_end : source->samples.frames;
    while (done < destination->frames) {
        if (source->position >= end) {
            if (!source->looping) {
                break;
            }
            source->position = source->loop_first;
        }
        size_t available = (size_t)(end - source->position);
        size_t frames = destination->frames - done < available ? destination->frames - done : available;
        size_t first = (size_t)source->position;
        if (source->reverse) {
            first = source->samples.frames - 1U - first;
            frames = 1U;
        }
        sulfur_status status = copy_frames(&source->samples, first, destination, done, frames);
        if (status != SULFUR_STATUS_SUCCESS) {
            *frames_read = done;
            return status;
        }
        source->position += frames;
        done += frames;
    }
    if (source->looping && source->position == end) {
        source->position = source->loop_first;
    }
    *frames_read = done;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_audio_source_reverse(sulfur_audio_source *source, bool reverse)
{
    source->reverse = reverse;
}

static sulfur_status read_stream(sulfur_audio_source *source, const sulfur_audio_buffer_view *destination,
                                 size_t *frames_read)
{
    bool ended = atomic_load_explicit(&source->queue_ended, memory_order_acquire);
    uint64_t read = atomic_load_explicit(&source->queue_read, memory_order_relaxed);
    uint64_t write = atomic_load_explicit(&source->queue_write, memory_order_acquire);
    size_t frames = write - read < destination->frames ? (size_t)(write - read) : destination->frames;
    if (frames > 0U) {
        sulfur_status status = queue_copy(source, destination, 0U, read, frames, false);
        if (status != SULFUR_STATUS_SUCCESS) {
            *frames_read = 0U;
            return status;
        }
        atomic_store_explicit(&source->queue_read, read + frames, memory_order_release);
    }
    size_t produced = frames;
    if (frames < destination->frames && !ended) {
        sulfur_audio_buffer_view silence;
        sulfur_audio_buffer_view_slice(destination, frames, destination->frames - frames, &silence);
        sulfur_audio_buffer_view_silence(&silence);
        source->starved += destination->frames - frames;
        produced = destination->frames;
    }
    source->position += produced;
    *frames_read = produced;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status read_generator(sulfur_audio_source *source, const sulfur_audio_buffer_view *destination,
                                    size_t *frames_read)
{
    size_t done = 0U;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    while (done < destination->frames) {
        size_t frames = destination->frames - done < GENERATOR_CHUNK_FRAMES ? destination->frames - done
                                                                              : GENERATOR_CHUNK_FRAMES;
        sulfur_audio_buffer_view chunk;
        size_t generated = 0U;
        status = sulfur_audio_buffer_view_slice(&source->scratch_view, 0U, frames, &chunk);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = source->generate(source->user, source->position, &chunk, &generated);
        }
        if (status == SULFUR_STATUS_SUCCESS && generated > frames) {
            status = SULFUR_STATUS_INVALID_RANGE;
        }
        if (status == SULFUR_STATUS_SUCCESS && generated > 0U) {
            status = copy_frames(&source->scratch_view, 0U, destination, done, generated);
        }
        if (status != SULFUR_STATUS_SUCCESS || generated == 0U) {
            break;
        }
        source->position += generated;
        done += generated;
        if (generated < frames) {
            break;
        }
    }
    *frames_read = done;
    return status;
}

sulfur_status sulfur_audio_source_read(sulfur_audio_source *source, const sulfur_audio_buffer_view *destination,
                                       size_t *frames_read)
{
    if (frames_read != NULL) {
        *frames_read = 0U;
    }
    if (source == NULL || destination == NULL || frames_read == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_audio_buffer_view_validate(destination);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (destination->format.sample_rate != source->format.sample_rate ||
        destination->format.channel_count != source->format.channel_count ||
        memcmp(destination->format.channels, source->format.channels,
               source->format.channel_count * sizeof(source->format.channels[0])) != 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (source->resource != NULL) {
        return read_resource(source, destination, frames_read);
    }
    return streamed(source) ? read_stream(source, destination, frames_read)
                            : read_generator(source, destination, frames_read);
}
