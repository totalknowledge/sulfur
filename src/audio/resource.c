#include <sulfur/audio.h>

#include <stdatomic.h>
#include <stdlib.h>

struct sulfur_audio_resource {
    atomic_size_t references;
    sulfur_audio_buffer *buffer;
    sulfur_audio_buffer_view view;
};

sulfur_status sulfur_audio_resource_create(const sulfur_audio_buffer_view *samples, sulfur_audio_resource **resource)
{
    if (resource != NULL) {
        *resource = NULL;
    }
    if (samples == NULL || resource == NULL || samples->frames == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_audio_buffer_view_validate(samples);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_audio_resource *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    status = sulfur_audio_buffer_create(&samples->format, samples->frames, &created->buffer);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_buffer_get_view(created->buffer, &created->view);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_buffer_view_convert(samples, &created->view);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_audio_buffer_destroy(created->buffer);
        free(created);
        return status;
    }
    atomic_init(&created->references, 1U);
    *resource = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_resource_retain(const sulfur_audio_resource *resource, sulfur_audio_resource **reference)
{
    if (resource == NULL || reference == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_resource *shared = (sulfur_audio_resource *)resource;
    size_t count = atomic_load_explicit(&shared->references, memory_order_relaxed);
    do {
        if (count == SIZE_MAX) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    } while (!atomic_compare_exchange_weak_explicit(&shared->references, &count, count + 1U, memory_order_relaxed,
                                                    memory_order_relaxed));
    *reference = shared;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_audio_resource_destroy(sulfur_audio_resource *resource)
{
    if (resource == NULL || atomic_fetch_sub_explicit(&resource->references, 1U, memory_order_acq_rel) != 1U) {
        return;
    }
    sulfur_audio_buffer_destroy(resource->buffer);
    free(resource);
}

sulfur_status sulfur_audio_resource_get_view(const sulfur_audio_resource *resource, sulfur_audio_buffer_view *view)
{
    if (resource == NULL || view == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *view = resource->view;
    return SULFUR_STATUS_SUCCESS;
}
