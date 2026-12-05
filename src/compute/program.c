#include "compute_internal.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

static _Atomic uint64_t sulfur_next_program_id = 0U;

bool sulfur_compute_features_supported(sulfur_compute_capabilities required,
                                        sulfur_compute_capabilities enabled)
{
    return (!required.integer_8 || enabled.integer_8) &&
           (!required.integer_16 || enabled.integer_16) &&
           (!required.integer_32 || enabled.integer_32) &&
           (!required.integer_64 || enabled.integer_64) &&
           (!required.float_16 || enabled.float_16) &&
           (!required.float_32 || enabled.float_32) &&
           (!required.float_64 || enabled.float_64) &&
           (!required.storage_buffer_8 || enabled.storage_buffer_8) &&
           (!required.storage_buffer_16 || enabled.storage_buffer_16) &&
           (!required.storage_buffer_integer_64 || enabled.storage_buffer_integer_64) &&
           (!required.storage_buffer_float_16 || enabled.storage_buffer_float_16) &&
           (!required.storage_buffer_float_32 || enabled.storage_buffer_float_32) &&
           (!required.storage_buffer_float_64 || enabled.storage_buffer_float_64) &&
           (!required.atomic_storage_buffer || enabled.atomic_storage_buffer) &&
           (!required.atomic_storage_image || enabled.atomic_storage_image) &&
           (!required.subgroup_arithmetic || enabled.subgroup_arithmetic) &&
           (!required.subgroup_ballot || enabled.subgroup_ballot) &&
           (!required.subgroup_vote || enabled.subgroup_vote) &&
           (!required.subgroup_shuffle || enabled.subgroup_shuffle) &&
           (!required.subgroup_compute || enabled.subgroup_compute) &&
           (!required.cooperative_matrix || enabled.cooperative_matrix) &&
           (!required.ray_query || enabled.ray_query) &&
           (!required.integer_dot_product || enabled.integer_dot_product);
}

uint32_t sulfur_spirv_find_entry(const uint32_t *words, size_t word_count,
    uint32_t execution_model, const char *entry_point)
{
    if (word_count < 5U || words[0] != 0x07230203U ||
        (words[1] & 0x00ff0000U) != 0x00010000U || words[3] == 0U || words[4] != 0U) {
        return 0U;
    }
    size_t length = strlen(entry_point);
    uint32_t entry = 0U;
    for (size_t position = 5U; position < word_count;) {
        const uint32_t count = words[position] >> 16U;
        const uint32_t opcode = words[position] & 0xffffU;
        if (count == 0U || count > word_count - position) {
            return 0U;
        }
        if (opcode == 15U) {
            if (count < 4U || words[position + 2U] >= words[3]) {
                return 0U;
            }
            const char *name = (const char *)&words[position + 3U];
            const char *end = memchr(name, '\0', (count - 3U) * sizeof(uint32_t));
            if (end == NULL) {
                return 0U;
            }
            if (words[position + 1U] == execution_model && (size_t)(end - name) == length &&
                memcmp(name, entry_point, length) == 0) {
                entry = words[position + 2U];
            }
        }
        position += count;
    }
    return entry;
}

sulfur_status sulfur_compute_program_create(const sulfur_compute_program_desc *desc,
                                             sulfur_compute_program **program)
{
    if (desc == NULL || program == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *program = NULL;
    if (desc->spirv == NULL || desc->entry_point == NULL ||
        desc->spirv_size < 20U || desc->spirv_size % sizeof(uint32_t) != 0U ||
        (desc->binding_count != 0U && desc->bindings == NULL) ||
        (desc->push_constant_size % 4U) != 0U ||
        desc->local_size[0] == 0U || desc->local_size[1] == 0U ||
        desc->local_size[2] == 0U) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    const size_t entry_length = strlen(desc->entry_point);
    if (entry_length == 0U) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    for (uint32_t i = 0U; i < desc->binding_count; ++i) {
        const sulfur_compute_binding_desc *binding = &desc->bindings[i];
        if (binding->kind > SULFUR_COMPUTE_UNIFORM_BUFFER ||
            binding->access < SULFUR_COMPUTE_READ ||
            binding->access > SULFUR_COMPUTE_READ_WRITE ||
            (binding->kind == SULFUR_COMPUTE_UNIFORM_BUFFER &&
             binding->access != SULFUR_COMPUTE_READ)) {
            return SULFUR_STATUS_INVALID_PROGRAM;
        }
        for (uint32_t j = 0U; j < i; ++j) {
            if (desc->bindings[j].binding == binding->binding) {
                return SULFUR_STATUS_INVALID_PROGRAM;
            }
        }
    }
    sulfur_compute_program *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->words = malloc(desc->spirv_size);
    created->entry_point = malloc(entry_length + 1U);
    if (desc->binding_count != 0U) {
        const size_t binding_bytes = (size_t)desc->binding_count * sizeof(*created->bindings);
        if (binding_bytes / sizeof(*created->bindings) != desc->binding_count) {
            sulfur_compute_program_destroy(created);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        created->bindings = malloc(binding_bytes);
    }
    if (created->words == NULL || created->entry_point == NULL ||
        (desc->binding_count != 0U && created->bindings == NULL)) {
        sulfur_compute_program_destroy(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(created->words, desc->spirv, desc->spirv_size);
    memcpy(created->entry_point, desc->entry_point, entry_length + 1U);
    created->word_count = desc->spirv_size / sizeof(uint32_t);
    const uint32_t entry_id = sulfur_spirv_find_entry(created->words, created->word_count, 5U, desc->entry_point);
    bool local_size_found = false;
    for (size_t position = 5U; entry_id != 0U && position < created->word_count; ) {
        const uint32_t count = created->words[position] >> 16U;
        const uint32_t opcode = created->words[position] & 0xFFFFU;
        if (opcode == 16U && count == 6U && created->words[position + 1U] == entry_id &&
            created->words[position + 2U] == 17U &&
            created->words[position + 3U] == desc->local_size[0] &&
            created->words[position + 4U] == desc->local_size[1] &&
            created->words[position + 5U] == desc->local_size[2]) {
            local_size_found = true;
        }
        position += count;
    }
    if (!local_size_found) {
        sulfur_compute_program_destroy(created);
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    if (desc->binding_count != 0U) {
        memcpy(created->bindings, desc->bindings,
               (size_t)desc->binding_count * sizeof(*created->bindings));
    }
    created->id = atomic_fetch_add_explicit(&sulfur_next_program_id, 1U, memory_order_relaxed) + 1U;
    created->binding_count = desc->binding_count;
    created->push_constant_size = desc->push_constant_size;
    memcpy(created->local_size, desc->local_size, sizeof(created->local_size));
    created->shared_memory_bytes = desc->shared_memory_bytes;
    created->required_features = desc->required_features;
    *program = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_compute_program_destroy(sulfur_compute_program *program)
{
    if (program == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (program->pipelines != 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    free(program->bindings);
    free(program->entry_point);
    free(program->words);
    free(program);
    return SULFUR_STATUS_SUCCESS;
}
