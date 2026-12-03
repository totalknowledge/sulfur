#include <sulfur/audio.h>

#include <stdlib.h>
#include <string.h>

enum { GENERATOR_CHUNK_FRAMES = 256 };

struct sulfur_audio_source {
    sulfur_audio_resource *resource;
    sulfur_audio_buffer_view samples;
    sulfur_audio_generate_fn generate;
    void *user;
    sulfur_audio_buffer *scratch;
    sulfur_audio_buffer_view scratch_view;
    sulfur_audio_format format;
    uint64_t position;
    bool looping;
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
    *source = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_source_create_generator(const sulfur_audio_format *format, sulfur_audio_generate_fn generate,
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

void sulfur_audio_source_destroy(sulfur_audio_source *source)
{
    if (source == NULL) {
        return;
    }
    sulfur_audio_resource_destroy(source->resource);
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

sulfur_status sulfur_audio_source_seek(sulfur_audio_source *source, uint64_t frame)
{
    if (source == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (source->resource != NULL && frame > source->samples.frames) {
        return SULFUR_STATUS_INVALID_RANGE;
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
    while (done < destination->frames) {
        if (source->position >= source->samples.frames) {
            if (!source->looping) {
                break;
            }
            source->position = 0U;
        }
        size_t available = source->samples.frames - (size_t)source->position;
        size_t frames = destination->frames - done < available ? destination->frames - done : available;
        sulfur_status status = copy_frames(&source->samples, (size_t)source->position, destination, done, frames);
        if (status != SULFUR_STATUS_SUCCESS) {
            *frames_read = done;
            return status;
        }
        source->position += frames;
        done += frames;
    }
    *frames_read = done;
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
    return source->resource != NULL ? read_resource(source, destination, frames_read)
                                    : read_generator(source, destination, frames_read);
}
