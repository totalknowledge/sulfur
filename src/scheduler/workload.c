#include "scheduler_internal.h"

#include <stdint.h>

sulfur_status sulfur_scheduler_validate(const sulfur_scheduler_workload *workload)
{
    if (workload == NULL || workload->program == NULL || workload->element_count == 0U ||
        workload->partition == NULL || workload->binding_count != workload->program->binding_count ||
        (workload->binding_count != 0U && workload->bindings == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t i = 0U; i < workload->binding_count; ++i) {
        const sulfur_scheduler_binding *binding = &workload->bindings[i];
        const sulfur_compute_binding_desc *expected = NULL;
        for (uint32_t j = 0U; j < workload->program->binding_count; ++j) {
            if (binding->binding == workload->program->bindings[j].binding) {
                expected = &workload->program->bindings[j];
            }
        }
        const uint32_t modes = (binding->bytes_per_element != 0U ? 1U : 0U) +
                               (binding->shared_bytes != 0U ? 1U : 0U) +
                               (binding->partial_bytes != 0U ? 1U : 0U);
        if (expected == NULL || modes != 1U ||
            (binding->bytes_per_element != 0U &&
             workload->element_count > SIZE_MAX / binding->bytes_per_element) ||
            binding->shared_bytes > SIZE_MAX ||
            binding->partial_bytes > SIZE_MAX ||
            ((expected->access & SULFUR_COMPUTE_READ) != 0U && binding->input == NULL) ||
            ((expected->access & SULFUR_COMPUTE_WRITE) != 0U &&
             binding->output == NULL && binding->partial_bytes == 0U) ||
            (binding->shared_bytes != 0U &&
             (expected->access != SULFUR_COMPUTE_READ || binding->output != NULL ||
              binding->collect != NULL)) ||
            (binding->partial_bytes != 0U &&
             ((expected->access & SULFUR_COMPUTE_WRITE) == 0U || binding->input != NULL ||
              binding->output != NULL || binding->collect == NULL)) ||
            (binding->partial_bytes == 0U && binding->collect != NULL) ||
            (binding->halo_elements != 0U &&
             (binding->bytes_per_element == 0U || binding->output != NULL ||
              expected->access != SULFUR_COMPUTE_READ))) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (binding->output != NULL) {
            const uintptr_t start = (uintptr_t)binding->output;
            const uint64_t bytes = workload->element_count * binding->bytes_per_element;
            if (bytes > UINTPTR_MAX - start) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            for (uint32_t j = 0U; j < i; ++j) {
                const sulfur_scheduler_binding *previous = &workload->bindings[j];
                if (previous->output == NULL) {
                    continue;
                }
                const uintptr_t other = (uintptr_t)previous->output;
                const uint64_t other_bytes = workload->element_count *
                                             previous->bytes_per_element;
                if (other_bytes > UINTPTR_MAX - other ||
                    (start < other + other_bytes && other < start + bytes)) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
            }
        }
        for (uint32_t j = 0U; j < i; ++j) {
            if (binding->binding == workload->bindings[j].binding) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

uint64_t sulfur_scheduler_capacity(const sulfur_device_info *info,
                                   const sulfur_scheduler_workload *workload)
{
    if (info == NULL || workload == NULL || workload->program == NULL) {
        return 0U;
    }
    const sulfur_compute_program *program = workload->program;
    uint64_t capacity = (uint64_t)info->limits.max_workgroup_count[0] * program->local_size[0];
    if (capacity > UINT32_MAX) {
        capacity = UINT32_MAX;
    }
    uint64_t per_element = 0U;
    uint64_t shared = 0U;
    for (uint32_t i = 0U; i < workload->binding_count; ++i) {
        const sulfur_scheduler_binding *binding = &workload->bindings[i];
        const sulfur_compute_binding_desc *descriptor = NULL;
        for (uint32_t j = 0U; j < program->binding_count; ++j) {
            if (program->bindings[j].binding == binding->binding) {
                descriptor = &program->bindings[j];
                break;
            }
        }
        if (descriptor == NULL) {
            return 0U;
        }
        const uint64_t range = descriptor->kind == SULFUR_COMPUTE_UNIFORM_BUFFER
            ? info->limits.max_uniform_buffer_range : info->limits.max_storage_buffer_range;
        if (binding->shared_bytes != 0U || binding->partial_bytes != 0U) {
            const uint64_t fixed_bytes = binding->shared_bytes != 0U
                ? binding->shared_bytes : binding->partial_bytes;
            if (fixed_bytes > range || fixed_bytes > UINT64_MAX / 2U ||
                shared > UINT64_MAX - fixed_bytes * 2U) {
                return 0U;
            }
            shared += fixed_bytes * 2U;
        } else {
            uint64_t limit = range / binding->bytes_per_element;
            if (binding->halo_elements != 0U) {
                const uint64_t halo = binding->halo_elements > UINT64_MAX / 2U
                    ? UINT64_MAX : binding->halo_elements * 2U;
                if (limit <= halo) {
                    return 0U;
                }
                limit -= halo;
                if (halo > UINT64_MAX / binding->bytes_per_element ||
                    halo * binding->bytes_per_element > UINT64_MAX / 2U ||
                    shared > UINT64_MAX - halo * binding->bytes_per_element * 2U) {
                    return 0U;
                }
                shared += halo * binding->bytes_per_element * 2U;
            }
            if (limit < capacity) {
                capacity = limit;
            }
            if (binding->bytes_per_element > UINT64_MAX / 2U ||
                per_element > UINT64_MAX - binding->bytes_per_element * 2U) {
                return 0U;
            }
            per_element += binding->bytes_per_element * 2U;
        }
    }
    uint64_t free_bytes = 0U;
    for (uint32_t i = 0U; i < info->memory_heap_count; ++i) {
        const sulfur_memory_heap *heap = &info->memory_heaps[i];
        uint64_t available = heap->size;
        if (heap->budget_available) {
            available = heap->budget > heap->usage ? heap->budget - heap->usage : 0U;
        }
        if (available > free_bytes) {
            free_bytes = available;
        }
    }
    const uint64_t allowance = free_bytes / 4U;
    if (shared > allowance) {
        return 0U;
    }
    if (per_element != 0U) {
        const uint64_t memory_limit = (allowance - shared) / per_element;
        if (memory_limit < capacity) {
            capacity = memory_limit;
        }
    }
    return capacity;
}
