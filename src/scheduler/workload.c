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
    for (uint32_t i = 0U; i < workload->binding_count; ++i) {
        const sulfur_scheduler_binding *in_b = &workload->bindings[i];
        if (in_b->input == NULL) {
            continue;
        }
        const uintptr_t in_start = (uintptr_t)in_b->input;
        const uint64_t in_bytes = in_b->shared_bytes != 0U
            ? in_b->shared_bytes : workload->element_count * in_b->bytes_per_element;
        if (in_bytes > UINTPTR_MAX - in_start) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        for (uint32_t j = 0U; j < workload->binding_count; ++j) {
            const sulfur_scheduler_binding *out_b = &workload->bindings[j];
            if (out_b->output == NULL) {
                continue;
            }
            const uintptr_t out_start = (uintptr_t)out_b->output;
            const uint64_t out_bytes = workload->element_count * out_b->bytes_per_element;
            if (out_bytes > UINTPTR_MAX - out_start) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            if (in_start < out_start + out_bytes && out_start < in_start + in_bytes) {
                const bool safe_inplace = in_b->shared_bytes == 0U &&
                                          in_b->halo_elements == 0U &&
                                          in_b->input == out_b->output &&
                                          in_b->bytes_per_element == out_b->bytes_per_element;
                if (!safe_inplace) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static uint64_t heap_available_from_info(const sulfur_device_info *info,
                                         const sulfur_memory_heap *heaps,
                                         uint32_t heap_count,
                                         bool prefer_device_local,
                                         bool *needs_staging_out)
{
    uint64_t best_local = 0U;
    uint64_t best_any = 0U;
    bool local_host_visible = false;
    for (uint32_t i = 0U; i < heap_count; ++i) {
        const sulfur_memory_heap *heap = &heaps[i];
        if (!heap->available && info->memory_type_count != 0U) {
            continue;
        }
        uint64_t available = heap->size;
        if (heap->budget_available) {
            available = heap->budget > heap->usage ? heap->budget - heap->usage : 0U;
        }
        bool has_local = false;
        bool has_host = false;
        bool compatible = info->memory_type_count == 0U;
        for (uint32_t t = 0U; t < info->memory_type_count; ++t) {
            const sulfur_memory_type *type = &info->memory_types[t];
            if (type->available && type->heap_index == heap->index &&
                (type->device_local || type->host_visible)) {
                compatible = true;
                has_local |= type->device_local;
                has_host |= type->host_visible;
            }
        }
        if (!compatible) {
            continue;
        }
        if (available > best_any) {
            best_any = available;
        }
        if ((has_local || heap->device_local) && available > best_local) {
            best_local = available;
            local_host_visible = has_host;
        }
    }
    if (needs_staging_out != NULL) {
        *needs_staging_out = info->memory_type_count == 0U ||
                             (best_local > 0U && !local_host_visible);
    }
    if (prefer_device_local && best_local > 0U) {
        return best_local;
    }
    return best_any > 0U ? best_any : best_local;
}

uint64_t sulfur_scheduler_device_available_bytes(const sulfur_scheduler_device *dev,
                                                 bool prefer_device_local)
{
    if (dev == NULL) {
        return 0U;
    }
    uint64_t available = 0U;
    sulfur_memory_stats stats = {0};
    if (dev->device != NULL && sulfur_device_memory_stats(dev->device, &stats) == SULFUR_STATUS_SUCCESS) {
        available = heap_available_from_info(&dev->info, stats.heaps, stats.heap_count,
                                             prefer_device_local, NULL);
        if (stats.heap_count > 0U && !stats.heaps[0].budget_available) {
            available = available > stats.allocated_bytes ? available - stats.allocated_bytes : 0U;
        }
    } else {
        available = heap_available_from_info(&dev->info, dev->info.memory_heaps,
                                             dev->info.memory_heap_count,
                                             prefer_device_local, NULL);
    }
    if (dev->memory_budget_override != 0U) {
        const uint64_t retained = dev->device != NULL ? stats.allocated_bytes : 0U;
        const uint64_t capped = dev->memory_budget_override > retained
            ? dev->memory_budget_override - retained : 0U;
        if (capped < available) {
            available = capped;
        }
    }
    return available;
}

static uint64_t scheduler_capacity_core(const sulfur_device_info *info,
                                        const sulfur_scheduler_device *dev,
                                        const sulfur_scheduler_workload *workload,
                                        uint64_t *preferred_out)
{
    if (preferred_out != NULL) {
        *preferred_out = 0U;
    }
    if (info == NULL || workload == NULL || workload->program == NULL) {
        return 0U;
    }
    const sulfur_compute_program *program = workload->program;
    uint64_t legal = (uint64_t)info->limits.max_workgroup_count[0] * program->local_size[0];
    if (legal > UINT32_MAX) {
        legal = UINT32_MAX;
    }
    uint64_t per_element = 0U;
    uint64_t shared = 0U;
    uint64_t max_upload_per_elem = 0U;
    uint64_t max_readback_per_elem = 0U;
    uint64_t max_fixed_staging = 0U;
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
            if (fixed_bytes > range || shared > UINT64_MAX - fixed_bytes) {
                return 0U;
            }
            shared += fixed_bytes;
            if (fixed_bytes > max_fixed_staging) {
                max_fixed_staging = fixed_bytes;
            }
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
                    shared > UINT64_MAX - halo * binding->bytes_per_element) {
                    return 0U;
                }
                shared += halo * binding->bytes_per_element;
            }
            if (limit < legal) {
                legal = limit;
            }
            if (per_element > UINT64_MAX - binding->bytes_per_element) {
                return 0U;
            }
            per_element += binding->bytes_per_element;
            if (binding->input != NULL && binding->bytes_per_element > max_upload_per_elem) {
                max_upload_per_elem = binding->bytes_per_element;
            }
            if (binding->output != NULL && binding->bytes_per_element > max_readback_per_elem) {
                max_readback_per_elem = binding->bytes_per_element;
            }
        }
    }
    bool needs_staging = false;
    uint64_t free_bytes = 0U;
    if (dev != NULL) {
        sulfur_memory_stats stats = {0};
        if (dev->device != NULL &&
            sulfur_device_memory_stats(dev->device, &stats) == SULFUR_STATUS_SUCCESS) {
            free_bytes = heap_available_from_info(info, stats.heaps, stats.heap_count,
                                                  true, &needs_staging);
            if (stats.heap_count > 0U && !stats.heaps[0].budget_available) {
                free_bytes = free_bytes > stats.allocated_bytes
                    ? free_bytes - stats.allocated_bytes : 0U;
            }
            /* Existing compatible device buffers will be reused rather than double-counted. */
            for (uint32_t b = 0U; b < dev->buffer_count; ++b) {
                sulfur_buffer_info binfo = {0};
                if (sulfur_buffer_get_info(dev->buffers[b], &binfo) == SULFUR_STATUS_SUCCESS) {
                    free_bytes = free_bytes > UINT64_MAX - binfo.allocated_size
                        ? UINT64_MAX : free_bytes + binfo.allocated_size;
                }
            }
        } else {
            free_bytes = heap_available_from_info(info, info->memory_heaps, info->memory_heap_count,
                                                  true, &needs_staging);
        }
        if (dev->memory_budget_override != 0U && dev->memory_budget_override < free_bytes) {
            free_bytes = dev->memory_budget_override;
        }
    } else {
        free_bytes = heap_available_from_info(info, info->memory_heaps, info->memory_heap_count,
                                              true, &needs_staging);
    }
    /* Shared-memory / CPU / integrated devices share host RAM with the OS and other devices. */
    const bool shared_physical = info->type != SULFUR_DEVICE_TYPE_DISCRETE_GPU;
    uint64_t legal_allowance = shared_physical ? (free_bytes / 2U) : ((free_bytes / 4U) * 3U);
    uint64_t pref_allowance = shared_physical ? (free_bytes / 4U) : (free_bytes / 2U);
    if (legal_allowance == 0U && free_bytes > 0U) {
        legal_allowance = free_bytes;
    }
    if (pref_allowance == 0U) {
        pref_allowance = legal_allowance;
    }
    uint64_t effective_shared = shared;
    uint64_t effective_per_elem = per_element;
    if (needs_staging && shared_physical) {
        const uint64_t staging_shared = info->memory_type_count == 0U
            ? shared : max_fixed_staging;
        if (effective_shared <= UINT64_MAX - staging_shared) {
            effective_shared += staging_shared;
        }
        const uint64_t stg_per_elem = info->memory_type_count == 0U
            ? per_element : (max_upload_per_elem + max_readback_per_elem);
        if (effective_per_elem <= UINT64_MAX - stg_per_elem) {
            effective_per_elem += stg_per_elem;
        }
    }
    if (effective_shared > legal_allowance) {
        return 0U;
    }
    uint64_t preferred = legal;
    if (effective_per_elem != 0U) {
        const uint64_t legal_mem = (legal_allowance - effective_shared) / effective_per_elem;
        if (legal_mem < legal) {
            legal = legal_mem;
        }
        if (effective_shared <= pref_allowance) {
            const uint64_t pref_mem = (pref_allowance - effective_shared) / effective_per_elem;
            if (pref_mem < preferred) {
                preferred = pref_mem;
            }
        } else {
            preferred = legal;
        }
    }
    if (preferred > legal) {
        preferred = legal;
    }
    if (preferred == 0U && legal > 0U) {
        preferred = legal;
    }
    if (preferred_out != NULL) {
        *preferred_out = preferred;
    }
    return legal;
}

uint64_t sulfur_scheduler_capacity(const sulfur_device_info *info,
                                   const sulfur_scheduler_workload *workload)
{
    return scheduler_capacity_core(info, NULL, workload, NULL);
}

uint64_t sulfur_scheduler_device_capacity(const sulfur_scheduler_device *dev,
                                          const sulfur_scheduler_workload *workload,
                                          uint64_t *preferred_out)
{
    if (dev == NULL) {
        if (preferred_out != NULL) {
            *preferred_out = 0U;
        }
        return 0U;
    }
    return scheduler_capacity_core(&dev->info, dev, workload, preferred_out);
}
