#ifndef SULFUR_COMPUTE_INTERNAL_H
#define SULFUR_COMPUTE_INTERNAL_H

#include <sulfur/compute.h>
#include "memory/memory_internal.h"

#include <time.h>

struct sulfur_compute_program {
    uint32_t *words;
    size_t word_count;
    char *entry_point;
    sulfur_compute_binding_desc *bindings;
    uint32_t binding_count;
    uint32_t push_constant_size;
    uint32_t local_size[3];
    uint32_t shared_memory_bytes;
    sulfur_compute_capabilities required_features;
    uint32_t pipelines;
};

struct sulfur_compute_pipeline {
    sulfur_compute_program *program;
    sulfur_device *device;
    VkDescriptorSetLayout descriptor_layout;
    VkPipelineLayout layout;
    VkPipeline handle;
    uint32_t executions;
    uint32_t timestamp_bits;
    double timestamp_period;
};

struct sulfur_compute_execution {
    sulfur_compute_pipeline *pipeline;
    sulfur_buffer **buffers;
    uint32_t buffer_count;
    VkDescriptorPool descriptor_pool;
    VkDescriptorSet descriptor_set;
    VkCommandBuffer command_buffer;
    VkFence fence;
    VkQueryPool query_pool;
    struct timespec submitted_at;
    sulfur_compute_timing timing;
    sulfur_status result;
    bool completed;
};

bool sulfur_compute_features_supported(sulfur_compute_capabilities required,
                                        sulfur_compute_capabilities enabled);
sulfur_status sulfur_compute_validate_dispatch(const sulfur_compute_pipeline *pipeline,
                                                const sulfur_compute_dispatch *dispatch);
double sulfur_compute_timestamp_seconds(uint64_t start, uint64_t end, uint32_t valid_bits,
                                         double period_nanoseconds);

#endif
