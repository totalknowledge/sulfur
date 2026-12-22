#include "compute_internal.h"

double sulfur_compute_timestamp_seconds(uint64_t start, uint64_t end, uint32_t valid_bits,
                                         double period_nanoseconds)
{
    const uint64_t mask = valid_bits >= 64U ? UINT64_MAX : (1ULL << valid_bits) - 1ULL;
    return (double)((end - start) & mask) * period_nanoseconds / 1.0e9;
}

sulfur_status sulfur_compute_validate_placement(const sulfur_compute_program *program,
    const sulfur_compute_dispatch *dispatch, const sulfur_device *device, bool allow_foreign)
{
    if (program == NULL || dispatch == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (dispatch->binding_count != program->binding_count ||
        (dispatch->binding_count != 0U && dispatch->bindings == NULL) ||
        dispatch->push_constant_size != program->push_constant_size ||
        (dispatch->push_constant_size != 0U && dispatch->push_constants == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t axis = 0U; axis < 3U; ++axis) {
        if (dispatch->workgroups[axis] == 0U ||
            (device != NULL && dispatch->workgroups[axis] > device->info->limits.max_workgroup_count[axis])) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    for (uint32_t i = 0U; i < program->binding_count; ++i) {
        const sulfur_compute_binding_description *expected = &program->bindings[i];
        const sulfur_compute_buffer_binding *actual = NULL;
        for (uint32_t j = 0U; j < dispatch->binding_count; ++j) {
            if (dispatch->bindings[j].binding == expected->binding) {
                if (actual != NULL) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                actual = &dispatch->bindings[j];
            }
        }
        if (actual == NULL || actual->buffer == NULL) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const sulfur_buffer *buffer = actual->buffer;
        if (device != NULL && !sulfur_device_shares_queue(buffer->device, device) && !allow_foreign) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (buffer->mapping != NULL || buffer->destroy_pending ||
            (buffer->compute_references != 0U && (device == NULL || buffer->device != device))) {
            return SULFUR_STATUS_RESOURCE_BUSY;
        }
        if (!sulfur_buffer_range_valid(buffer->size, actual->offset, actual->size)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        if (expected->kind == SULFUR_COMPUTE_STORAGE_BUFFER) {
            if ((buffer->usage & SULFUR_BUFFER_STORAGE) == 0U ||
                (device != NULL &&
                 (actual->offset % device->info->limits.min_storage_buffer_offset_alignment != 0U ||
                  actual->size > device->info->limits.max_storage_buffer_range))) {
                return SULFUR_STATUS_UNSUPPORTED;
            }
        } else if ((buffer->usage & SULFUR_BUFFER_UNIFORM) == 0U ||
                   (device != NULL &&
                    (actual->offset % device->info->limits.min_uniform_buffer_offset_alignment != 0U ||
                     actual->size > device->info->limits.max_uniform_buffer_range))) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}


sulfur_status sulfur_compute_validate_dispatch(const sulfur_compute_pipeline *pipeline,
    const sulfur_compute_dispatch *dispatch)
{
    if (pipeline == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_compute_validate_placement(pipeline->program, dispatch, pipeline->device, false);
}
